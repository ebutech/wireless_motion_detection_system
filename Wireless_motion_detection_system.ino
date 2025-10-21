#include <SoftwareSerial.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ===== GSM SIM800L CONFIG =====
// Define the RX and TX pins for the SoftwareSerial communication with the SIM800L module.
// Ensure these pins are connected correctly:
// Nano RX (Pin 7) -> SIM800L TX
// Nano TX (Pin 8) -> SIM800L RX
SoftwareSerial sim800(7, 8); 

// ===== LCD CONFIG =====
// Initialize the LiquidCrystal_I2C object.
// The address 0x27 is common for 16x2 I2C LCDs, but can vary (e.g., 0x3F).
// If your LCD doesn't work, try 0x3F or use an I2C scanner sketch to find the correct address.
LiquidCrystal_I2C lcd(0x27, 16, 2); 

// ===== ULTRASONIC SENSOR CONFIG (HC-SR04) =====
// Define the digital pins connected to the HC-SR04's Trig and Echo pins.
const int trigPin = 2; // Trigger pin for sending ultrasonic pulse
const int echoPin = 3; // Echo pin for receiving reflected pulse

// ===== DETECTION SETTINGS =====
// Distance threshold in centimeters at which an object is considered "detected".
const unsigned int detectionThresholdCm = 100;  

// Number of consecutive readings below the threshold required to confirm detection.
// This helps to filter out spurious single readings and provides stability.
const uint8_t consecutiveReadingsNeeded = 2;    

// Cooldown period in milliseconds between sending SMS alerts.
// This prevents sending too many messages if an object remains detected for a long time.
const unsigned long smsCooldownMs = 30000UL;    // 30 seconds

// Interval in milliseconds at which the ultrasonic sensor takes a new measurement.
// A shorter interval means more frequent checks, a longer one saves power/CPU cycles.
const unsigned long measurementIntervalMs = 200UL; // 0.2 seconds

// ===== PHONE NUMBER FOR SMS ALERTS =====
// IMPORTANT: Replace with the actual phone number you want to send alerts to.
// Use international format (e.g., +2348031234567 for Nigeria).
String phoneNumber = "+234XXXXXXXXXX"; // <--- Replace with your real number

// ===== STATE VARIABLES =====
// Counter to track consecutive readings below the detection threshold.
uint8_t stableCount = 0;

// Flag to indicate if an alert is currently active (SMS sent, waiting for object to move away).
bool currentlyTriggered = false;

// Stores the time (in milliseconds) when the last SMS alert was sent.
unsigned long lastSmsTime = 0;

// Stores the time (in milliseconds) when the last distance measurement was taken.
unsigned long lastMeasurementTime = 0;

void setup() {
  // Initialize digital pins for the ultrasonic sensor
  pinMode(trigPin, OUTPUT); // Trig pin as output
  pinMode(echoPin, INPUT);  // Echo pin as input

  // Initialize the I2C LCD display
  lcd.init();      // Initialize the LCD
  lcd.backlight(); // Turn on the LCD backlight
  lcd.clear();     // Clear any existing display content
  lcd.setCursor(0, 0); // Set cursor to column 0, row 0
  lcd.print("ULTRASONIC MD"); // Display welcome message
  lcd.setCursor(0, 1); // Set cursor to column 0, row 1
  lcd.print("Starting..."); // Display starting message
  delay(2000); // Wait for 2 seconds

  // Initialize serial communication for debugging via Arduino Serial Monitor
  Serial.begin(9600); // Standard baud rate for debugging
  
  // Initialize SoftwareSerial communication with the SIM800L module
  sim800.begin(9600); // Ensure this matches the SIM800L's baud rate

  lcd.clear();
  lcd.print("Init GSM...");
  delay(1000);

  // ===== GSM SIM800L INITIALIZATION =====
  // Send basic AT commands to configure the SIM800L module.
  // sendCommand function handles printing responses to Serial Monitor for debugging.
  sendCommand("AT");                // Attention test - checks if module is responding
  sendCommand("ATE0");              // Disable command echo - prevents repeated output
  sendCommand("AT+CMGF=1");         // Set SMS to text mode (important for plain text SMS)
  sendCommand("AT+CSCS=\"GSM\"");   // Use GSM character set for SMS (standard)
  sendCommand("AT+CNMI=2,2,0,0,0"); // Configure new message indications (optional, but good practice)

  // ===== NETWORK REGISTRATION =====
  // Loop to wait for the SIM800L module to register to the cellular network.
  lcd.clear();
  lcd.print("Wait Network...");
  bool networkReady = false;

  // Try for up to 30 seconds to register to the network.
  for (int i = 0; i < 30; i++) { 
    sim800.println("AT+CREG?"); // Query network registration status
    delay(1000); // Wait 1 second for response

    // Check SIM800L's response for network registration status.
    // "+CREG: 0,1" means registered home network.
    // "+CREG: 0,5" means registered roaming.
    if (sim800.find("+CREG: 0,1") || sim800.find("+CREG: 0,5")) {
      networkReady = true; // Network is ready
      break; // Exit the loop
    }
  }

  lcd.clear();
  if (networkReady) {
    lcd.print("Network Ready!"); // Display success message on LCD
    Serial.println("GSM Network Registered.");
  } else {
    lcd.print("No Network!");    // Display failure message on LCD
    Serial.println("Failed to register to GSM Network.");
  }

  delay(2000); // Keep message on screen for 2 seconds
  lcd.clear();
  lcd.print("System Ready");
  delay(1000);
  lcd.clear(); // Clear LCD for main loop display
}

// ===== MAIN LOOP =====
void loop() {
  // Get current time for non-blocking operations
  unsigned long currentMillis = millis();

  // Only measure distance at the defined interval
  if (currentMillis - lastMeasurementTime >= measurementIntervalMs) {
    lastMeasurementTime = currentMillis; // Update last measurement time

    // Measure distance using the ultrasonic sensor
    unsigned int dist = readDistanceCm();

    // Handle case where ultrasonic sensor doesn't get a valid reading (timeout)
    if (dist == 0xFFFF) {
      lcd.setCursor(0, 0);
      lcd.print("No Echo        "); // Display "No Echo" if no sound returns
      lcd.setCursor(0, 1);
      lcd.print("Waiting...     "); // Indicate waiting for a reading
    } else {
      // Display the current measured distance on the LCD
      lcd.setCursor(0, 0);
      lcd.print("Dist: ");
      lcd.print(dist);
      lcd.print(" cm   "); // Pad with spaces to clear previous digits

      // ===== DETECTION LOGIC =====
      // Check if the measured distance is within the detection threshold
      if (dist <= detectionThresholdCm) {
        stableCount++; // Increment counter for consecutive close readings
        lcd.setCursor(0, 1);
        lcd.print("Object Close   "); // Display "Object Close"
      } else {
        stableCount = 0; // Reset counter if object moves away or is not close
        lcd.setCursor(0, 1);
        lcd.print("No Motion      "); // Display "No Motion"
      }

      // Check if the object has been stably detected and an SMS alert needs to be sent
      if (stableCount >= consecutiveReadingsNeeded && !currentlyTriggered) {
        // Check if enough time has passed since the last SMS was sent (cooldown)
        if (currentMillis - lastSmsTime >= smsCooldownMs) {
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("Sending Alert..."); // Display message while sending SMS

          // Send the SMS alert
          sendSMS(phoneNumber, "⚠️ Motion Detected! Object is within " + String(detectionThresholdCm) + "cm of the sensor.");
          
          lastSmsTime = currentMillis;  // Update the time of the last SMS
          currentlyTriggered = true;    // Set flag that an alert is currently active
        }
        stableCount = 0; // Reset stableCount after a trigger (or if trying to trigger)
      }

      // Reset the 'currentlyTriggered' flag if the object moves significantly away
      // This allows new alerts to be sent if the object re-enters the detection zone later.
      if (currentlyTriggered && dist > detectionThresholdCm + 20) { // Add some hysteresis (20cm)
        currentlyTriggered = false; // Reset trigger
        Serial.println("Object moved away, trigger reset.");
      }
    }
  }

  // --- Other non-blocking tasks can go here ---
  // e.g., Read other sensors, update other displays, check for incoming SMS
}

// ===== READ DISTANCE FUNCTION (HC-SR04 Ultrasonic Sensor) =====
// Returns the distance in centimeters, or 0xFFFF (65535) if no echo is received.
unsigned int readDistanceCm() {
  // Clear the trigPin by setting it LOW for a moment
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);

  // Set the trigPin HIGH for 10 microseconds to send a pulse
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  // Measure the duration of the pulse on the echoPin.
  // `pulseIn` waits for the echoPin to go HIGH, then measures how long it stays HIGH.
  // 38000UL is a timeout for approximately 6.5 meters. If no pulse is received within this time, it returns 0.
  unsigned long duration = pulseIn(echoPin, HIGH, 38000UL); 

  // If duration is 0, it means no echo was received (timeout).
  if (duration == 0) return 0xFFFF; // Return a special value to indicate no reading

  // Convert the duration to distance in centimeters.
  // Speed of sound is approx. 343 meters/second or 0.0343 cm/microsecond.
  // The pulse travels to the object and back, so divide by 2.
  // (duration * 0.0343) / 2 = duration / 58.2 = duration / 58 (approx)
  unsigned int distanceCm = duration / 58UL; 

  // Clamp the maximum reported distance to a reasonable value (e.g., 400cm or 4 meters).
  // This prevents extremely large or erroneous readings from being reported.
  if (distanceCm > 400) distanceCm = 400; 
  
  return distanceCm;
}

// ===== SEND SMS FUNCTION =====
// Sends an SMS message to the specified phone number.
void sendSMS(String number, String message) {
  Serial.println("Attempting to send SMS to: " + number);
  Serial.println("Message: " + message);

  sim800.println("AT+CMGF=1"); // Ensure text mode
  delay(500); // Wait for command to be processed

  sim800.print("AT+CMGS=\""); // Command to send SMS
  sim800.print(number);      // Recipient phone number
  sim800.println("\"");      // Close command string
  delay(500);                // Wait for command to be processed

  sim800.println(message);   // The actual message content
  delay(500);                // Wait for message to be buffered

  sim800.write(26);          // ASCII 26 (Ctrl+Z) to send the message
  delay(5000);               // Wait longer for SMS to be sent and network response.
                             // A typical SMS send can take 3-5 seconds.

  // Optional: Read SIM800L response to confirm SMS sent (e.g., "CMGS: <MR>")
  // This code currently doesn't do robust response parsing.
  while (sim800.available()) {
    Serial.write(sim800.read());
  }

  Serial.println("SMS send command initiated.");
}

// ===== SEND AT COMMAND (Utility Function) =====
// Sends an AT command to the SIM800L module and prints its response to the Serial Monitor.
void sendCommand(String cmd) {
  Serial.print("Sending: ");
  Serial.println(cmd);
  sim800.println(cmd); // Send the command to SIM800L
  delay(300);          // Short delay to allow module to process and respond

  Serial.print("Response: ");
  // Read and print any available response from the SIM800L module
  while (sim800.available()) {
    Serial.write(sim800.read());
  }
  Serial.println(); // Newline for cleaner output
}