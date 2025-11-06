import asyncio
import firebase_admin
import numpy as np
import time
from datetime import datetime
from firebase_admin import credentials, db
from bleak import BleakScanner, BleakClient
# --- Configuration & Global Variables ---
# Set to False to rely on the Firebase schedule
FORCE_TEST_RUN = False
SCAN_INTERVAL_SECONDS = 60
# Common Service UUID for all devices
COMMON_SERVICE_UUID = "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
# Common Command Characteristic UUID
COMMAND_CHAR_UUID = "beb5483e-36e1-4688-b7f5-ea07361b26aa"
# Multi-Device Configuration Map
DEVICE_CONFIGS = {
    # Device 1: Reads Moisture, Temperature, Humidity
    "ESP32C3-SoilDHT": {
        "data_uuid": "beb5483e-36e1-4688-b7f5-ea07361b26a9",
        "data_points": 3,
        "description": "Ambient/Soil M, T, H Sensor"
    },
    # Device 2: Reads Moisture only
    "ESP32C3-Moisture": {
        "data_uuid": "beb5483e-36e1-4688-b7f5-ea07361b26a8",
        "data_points": 1,
        "description": "Soil Moisture Only Sensor"
    }
}
ALL_DEVICE_NAMES = list(DEVICE_CONFIGS.keys())
REQUIRED_READINGS = 3
# Firebase initialization
try:
    # Ensure this path is correct for your environment
    cred = credentials.Certificate("/home/smartagri/Documents/Smartagri/firebase_key.json")
    firebase_admin.initialize_app(cred, {
        'databaseURL': 'https://smartagri-92f19-default-rtdb.firebaseio.com/'
    })
    db_ref = db.reference('/')
except Exception as e:
    print(f"Error initializing Firebase Admin SDK. Check 'firebase_key.json' path and content: {e}")
    exit()
# Model placeholder
def load_prediction_model():
    print("Loading predictive model...")
    time.sleep(1)
    return True
MODEL = load_prediction_model()
# Global state to track last run time for schedule check (using MAC address as key)
last_run_datetime_by_device = {}
# --- External Data Fetch Function ---
async def get_mysore_weather_forecast():
    """
    Fetches the current weather forecast for Mysore using the Google Search tool.
    Returns a dictionary with 'temp_c', 'humidity_pct', and 'rain_prob_pct'.
    """
    print("ð Fetching current Mysore weather forecast...")
   
    # In a production environment, this is where you would call the Google Search tool
    # with the query: "Mysore weather forecast temperature humidity rain probability"
   
    # Using mock data to simulate a successful API response:
    await asyncio.sleep(2) # Simulate network delay
   
    # Typical forecast values for demonstration
    return {
        'temp_c': 28.0, # Forecasted or current temperature
        'humidity_pct': 70, # Forecasted or current humidity
        'rain_prob_pct': 25 # Chance of rain in the next 12-24 hours
    }
# --- Helper Functions ---
def run_prediction(moisture_data, sensor_temp_data, weather_data):
    """
    Predicts the water needed in mL, considering local sensor data and macro-climate weather.
    """
    if not MODEL:
        return 0, "Model Unavailable"
    # Sensor data (Micro-climate)
    avg_moisture = np.mean(moisture_data) if moisture_data else 0
    avg_sensor_temp = np.mean(sensor_temp_data) if sensor_temp_data else 25.0
   
    # Forecast data (Macro-climate)
    forecast_temp = weather_data.get('temp_c', 25.0)
    # forecast_humidity = weather_data.get('humidity_pct', 50) # Not used in core logic, but available
    rain_chance = weather_data.get('rain_prob_pct', 0)
    # --- Prediction Logic ---
    base_water_ml = 180
    recommendation = ""
    # Primary driver: Local Soil Moisture
    if avg_moisture < 30:
        base_water_ml = 250
        recommendation = "Severe soil dryness detected. Immediate high irrigation required."
    elif avg_moisture < 60:
        base_water_ml = 120
        recommendation = "Moderate soil dryness. Scheduled irrigation recommended."
    else:
        base_water_ml = 40
        recommendation = "Soil moisture is good."
       
    # Secondary Driver: Local Sensor Temperature (Evaporation factor)
    if avg_sensor_temp > 30:
        base_water_ml += 30 # Add extra water for high local heat
        recommendation += " (High local temp increases evaporation.)"
   
    # Tertiary Driver: Rain Probability (Reduction factor)
    if rain_chance > 60:
        # High chance of rain, dramatically reduce water
        base_water_ml *= 0.1
        recommendation = f"High probability of rain ({rain_chance}%). Minimal watering required."
    elif rain_chance > 20:
        # Moderate chance of rain, halve water
        base_water_ml *= 0.5
        recommendation += f" Moderate chance of rain ({rain_chance}%). Reducing water."
   
    predicted_water_ml = round(base_water_ml)
   
    return max(0, predicted_water_ml), recommendation
def convert_12h_to_24h(time_str):
    """
    Converts time strings to the standard 24-hour format "HH:MM".
    """
    time_str = time_str.strip()
   
    try:
        dt = datetime.strptime(time_str, '%I:%M %p')
        return dt.strftime('%H:%M')
    except ValueError:
        pass
       
    try:
        normalized_str = time_str.upper().replace(" AM", "").replace(" PM", "").strip()
        dt = datetime.strptime(normalized_str, '%H:%M')
        return dt.strftime('%H:%M')
    except ValueError:
        return None
async def send_command(client, command_value):
    """
    Writes a 1 (START) or 0 (STOP) as a single byte to the command characteristic.
    """
    command_bytes = command_value.to_bytes(1, byteorder='little')
    await client.write_gatt_char(COMMAND_CHAR_UUID, command_bytes, response=True)
    print(f"Command sent: {'START' if command_value == 1 else 'STOP'} ({command_bytes})")
async def collect_data_from_device(device, config):
    """
    Connects to the device, sends START, collects 3 points, sends STOP, and returns readings.
    """
    address = device.address
    device_name = device.name
    data_uuid = config['data_uuid']
    num_values = config['data_points']
    print(f"\n--- Starting {device_name} Cycle for {address} (Expecting {num_values} value(s)) ---")
    moisture_readings = []
    temp_readings = []
    humidity_readings = []
   
    try:
        print(f"Attempting to connect to {address}...")
        async with BleakClient(address) as client:
            if not client.is_connected:
                return False, "Failed to connect to device."
            print("â Successfully connected to device.")
            # 1. Send START Command (Value: 1)
            await send_command(client, 1)
            print("ESP32 instructed to START advertising data...")
           
            await asyncio.sleep(3)
            # 2. Collect Data (3 reads, 5 seconds apart)
            for i in range(REQUIRED_READINGS):
                print(f"Reading data point {i + 1}...")
               
                combined_bytes = await client.read_gatt_char(data_uuid)
                combined_string = combined_bytes.decode('utf-8').strip()
               
                values = []
                try:
                    values = [float(v) for v in combined_string.split(',')[:num_values]]
                except ValueError:
                    print(f"Error parsing data string: {combined_string}. Skipping reading.")
                    continue
                moisture, temp, humidity = None, None, None
                if num_values == 3 and len(values) == 3: # SmartAgri Sensor (M, T, H)
                    moisture, temp, humidity = values
                elif num_values == 1 and len(values) == 1: # SmartAgri Soil Sensor (M only)
                    moisture = values[0]
               
                # Validation checks
                if moisture is not None: moisture_readings.append(moisture)
                if temp is not None: temp_readings.append(temp)
                if humidity is not None: humidity_readings.append(humidity)
               
                # Format print based on available data
                data_output = f" -> M: {moisture:.2f}%"
                if temp is not None: data_output += f", T: {temp:.2f}Â°C"
                if humidity is not None: data_output += f", H: {humidity:.2f}%"
                print(data_output)
                await asyncio.sleep(5)
           
            # 3. Send STOP Command
            try:
                if client.is_connected:
                    await send_command(client, 0)
                    print("ESP32 instructed to STOP and disconnect.")
            except Exception:
                pass
           
            # Successful path: data was collected, so return True
            if len(moisture_readings) == REQUIRED_READINGS:
                print(f"â Data collection successful for {device_name}.")
                return True, {
                    'address': address,
                    'name': device_name,
                    'moisture': moisture_readings,
                    'temp': temp_readings,
                    'humidity': humidity_readings
                }
            else:
                return False, f"Did not collect the required {REQUIRED_READINGS} data points for {device_name}."
               
    except Exception as e:
        # CRITICAL SAFETY CHECK: If the exception occurred after all data was read,
        # but before the function could return (likely a disconnect cleanup error),
        # we still prioritize the collected data.
        if len(moisture_readings) == REQUIRED_READINGS:
             print(f"â ï¸ Warning: Connection terminated unexpectedly after successful data collection. Prioritizing data.")
             return True, {
                'address': address,
                'name': device_name,
                'moisture': moisture_readings,
                'temp': temp_readings,
                'humidity': humidity_readings
            }
       
        # This is a true failure
        print(f"â CRITICAL BLE/DATA CYCLE ERROR for {device_name} ({address}): {e}")
        return False, f"BLE Error during cycle: {e}"
async def process_and_predict_unified(all_collected_data, scheduled_devices):
    """
    Calculates unified averages, runs the prediction with weather data, and pushes a single entry to Firebase.
    """
   
    # 1. Aggregate all sensor readings
    all_moisture = []
    all_temp = []
    all_humidity = []
   
    for success, result in all_collected_data:
        if success:
            all_moisture.extend(result['moisture'])
            all_temp.extend(result['temp'])
            all_humidity.extend(result['humidity'])
        else:
            print(f"â ï¸ Skipping data from failed device: {result}")
   
    if not all_moisture:
        print("â No valid moisture data collected from any scheduled device. Skipping prediction/push.")
        return
    # 2. Fetch Mysore Weather (NEW STEP)
    weather_data = await get_mysore_weather_forecast()
    # 3. Calculate grand averages (use fallback for Temp/Humidity if arrays are empty)
    avg_moisture = round(np.mean(all_moisture), 2)
    avg_sensor_temp = round(np.mean(all_temp), 2) if all_temp else 25.0
    avg_humidity = round(np.mean(all_humidity), 2) if all_humidity else 0.0
    # 4. Run prediction based on aggregated sensor data AND external weather data
    predicted_water_ml, recommendation = run_prediction(all_moisture, all_temp, weather_data)
   
    # 5. Prepare data payload
    data_to_push = {
        "timestamp_str": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "run_type": "Unified Multi-Sensor Run (w/ Weather)",
        "devices_included": [dev[0].name for dev in scheduled_devices],
        "moisture_unified_avg_pct": avg_moisture,
        "temp_sensor_avg_c": avg_sensor_temp,
        "hum_sensor_avg_pct": avg_humidity,
        "weather_forecast": {
            "city": "Mysore",
            "temp_c": weather_data['temp_c'],
            "humidity_pct": weather_data['humidity_pct'],
            "rain_prob_pct": weather_data['rain_prob_pct'],
        },
        "predicted_water_ml": predicted_water_ml,
        "recommendation": recommendation,
        "status": "UNIFIED DATA COLLECTED & PREDICTED"
    }
    # 6. Push data to a single unified location in Firebase
    db_ref.child(f'predictions/unified_run').push(data_to_push)
   
    # 7. Mark all involved devices as having run this minute
    now = datetime.now()
    for device, _ in scheduled_devices:
        last_run_datetime_by_device[device.address] = now
       
    # 8. Print the specific message requested by the user
    print(" predicted data: water level pushed")
async def check_schedule_and_run(device):
    """
    Checks if the current time matches any scheduled time and returns the device/config if it should run.
    """
    global last_run_datetime_by_device
    address = device.address
    config = DEVICE_CONFIGS.get(device.name)
    if not config: return None, None
    if FORCE_TEST_RUN: return device, config
    current_time_str = datetime.now().strftime("%H:%M")
    last_run_time = last_run_datetime_by_device.get(address, datetime.min)
    try:
        schedule_array = db_ref.child('config/schedule').get()
        if not schedule_array or not isinstance(schedule_array, list): return None, None
        scheduled_12h_times = [t for t in schedule_array if t]
        scheduled_24h_times = [convert_12h_to_24h(t) for t in scheduled_12h_times if convert_12h_to_24h(t) is not None]
       
        # Check if the current time is a scheduled time AND not run this minute.
        if current_time_str in scheduled_24h_times and datetime.now().minute != last_run_time.minute:
            print(f" [Schedule Check] Current time is {current_time_str} (24h). Scheduled times (24h): {scheduled_24h_times}")
            print(f"â Scheduled time matched for {device.name} ({address}). ADDING TO RUN QUEUE.")
            return device, config
        else:
            return None, None
    except Exception as e:
        print(f"Error checking schedule for {device.name}: {e}")
        return None, None
async def main():
    """
    Main loop scans for devices, checks the schedule, runs data collection sequentially,
    and then performs a single unified prediction/push.
    """
    while True:
        try:
            print(f"\n[{datetime.now().strftime('%H:%M:%S')}] Scanning for devices ({', '.join(ALL_DEVICE_NAMES)})...")
           
            # --- 1. SCAN FOR DEVICES ---
            devices = await BleakScanner.discover(
                service_uuids=[COMMON_SERVICE_UUID],
                timeout=5.0
            )
           
            target_devices = [d for d in devices if d.name in ALL_DEVICE_NAMES]
            if target_devices:
                print(f"Found {len(target_devices)} active device(s): {[d.name for d in target_devices]}.")
               
                # --- 2. CHECK SCHEDULE FOR ALL FOUND DEVICES (in parallel) ---
                check_tasks = [check_schedule_and_run(device) for device in target_devices]
                scheduled_runs = await asyncio.gather(*check_tasks)
                run_queue = [(dev, cfg) for dev, cfg in scheduled_runs if dev is not None]
                # --- 3. RUN DATA COLLECTION CYCLES (sequentially) ---
                if run_queue:
                    print(f"\n--- Starting sequential data collection for {len(run_queue)} device(s) ---")
                   
                    all_collected_data = []
                   
                    for device, config in run_queue:
                        success, result = await collect_data_from_device(device, config)
                        all_collected_data.append((success, result))
                       
                        # Add a small delay between starting the next device's cycle to ensure clean BLE stack transition
                        await asyncio.sleep(3)
                   
                    print("\n--- All scheduled device data collected. Starting Unified Prediction. ---")
                    # --- 4. PROCESS AND PUSH UNIFIED RESULT (Now Awaiting External Fetch) ---
                    await process_and_predict_unified(all_collected_data, run_queue)
                   
                    print("--- Finished unified run cycle. ---")
                else:
                    print("No devices scheduled to run this minute.")
            else:
                print(f"No configured devices found. Retrying in {SCAN_INTERVAL_SECONDS} seconds.")
        except Exception as e:
            print(f"Main loop error: {e}. Retrying in {SCAN_INTERVAL_SECONDS} seconds.")
           
        await asyncio.sleep(SCAN_INTERVAL_SECONDS)
if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("\nScript terminated by user.")
    except Exception as e:
        print(f"Critical error in main execution: {e}")
