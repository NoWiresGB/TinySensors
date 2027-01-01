#include <Arduino.h>

#include "../../NetworkDefs/TinySensorsNodeTypes.h"
// define the sensor type, so we have the correct payload definition
#define IS_SENSOR_TEMP_RH
#include "../../NetworkDefs/TinySensorsNodePayload.h"

// RF-related includes
#include <RFM69.h>
#include <RFM69_ATC.h>

// SHT31 sensor to provide the data
#include <Adafruit_SHT31.h>

// radio network parameters
#define NODEID      3
#define NETWORKID   90
#define GATEWAYID   1

#define FREQUENCY     RF69_433MHZ
#define ENCRYPTKEY    "sampleEncryptKey" // 16 character key for the network
#define ENABLE_ATC    // enable auto-transmission control

#define SERIAL_BAUD 115200

// how often report the measurements
unsigned long transmitPeriod = 60000;
// this will ensure that we'll send a measurement straight away
unsigned long lastSend = 2 * transmitPeriod;

#ifdef ENABLE_ATC
  RFM69_ATC radio;
#else
  RFM69 radio;
#endif

// tempearture sensor
Adafruit_SHT31 sht31 = Adafruit_SHT31();
float temperature;
float humidity;

// calibration values - using arrays for interpolation
// Temperature offset array (temperature, offset)
float tempOffsets[][2] = {
  {20.0, -2.0}   // 10°C, -2.0°C offset
};
int numTempOffsets = 5;

// Humidity offset array (humidity, offset)
float humOffsets[][2] = {
  {50.0, -2.8}   // 30%RH, -2.8%RH offset
};
int numHumOffsets = 4;

// Helper function to interpolate offset values
float interpolateOffset(float value, float offsets[][2], int numOffsets) {
  // If value is below the first point, return the first offset
  if (value <= offsets[0][0]) {
    return offsets[0][1];
  }
  
  // If value is above the last point, return the last offset
  if (value >= offsets[numOffsets-1][0]) {
    return offsets[numOffsets-1][1];
  }
  
  // Find the two points that bracket our value
  for (int i = 0; i < numOffsets - 1; i++) {
    if (value >= offsets[i][0] && value <= offsets[i+1][0]) {
      // Linear interpolation
      float x1 = offsets[i][0];
      float x2 = offsets[i+1][0];
      float y1 = offsets[i][1];
      float y2 = offsets[i+1][1];
      
      // Interpolate: y = y1 + (y2 - y1) * (x - x1) / (x2 - x1)
      return y1 + (y2 - y1) * (value - x1) / (x2 - x1);
    }
  }
  
  // Fallback - return the last offset if something goes wrong
  return offsets[numOffsets-1][1];
}

// battery reading
int VBatPin = A0;    // Reads in the analogue number of voltage
//#define VBATTPIN A0
unsigned long VBat = 0; // This will hold the batery pack voltage 2000->3000mv
long Vanalog = 0; // Raw ADC readings of battery voltage

void setup() {
  Serial.begin(SERIAL_BAUD);
  Serial.println("TInySensors node starting up");
  radio.initialize(FREQUENCY,NODEID,NETWORKID);

  radio.encrypt(ENCRYPTKEY);
  char buff[50];
  sprintf(buff, "\nTransmitting at %d Mhz...", FREQUENCY==RF69_433MHZ ? 433 : FREQUENCY==RF69_868MHZ ? 868 : 915);
  Serial.println(buff);

  if (! sht31.begin(0x44)) {
    Serial.println("Couldn't find SHT31");
  }

  // make sure the heater is disabled
  sht31.heater(false);
 
  // set the VRef to the internal 1.1V
  analogReference(INTERNAL1V1);
  // do an initial reading, which we discard
  Vanalog = analogRead(VBatPin);
}

void loop() {
  // check for any received packets
  // we don't expect anything, but let's be nice
  if (radio.receiveDone()) {
    Serial.print('[');
    Serial.print(radio.SENDERID, DEC);
    Serial.print("] ");
    for (byte i = 0; i < radio.DATALEN; i++) {
      Serial.print((char)radio.DATA[i]);
    }
    Serial.print("   [RX_RSSI:");
    Serial.print(radio.readRSSI());
    Serial.print("]");

    if (radio.ACKRequested())
    {
      radio.sendACK();
      Serial.print(" - ACK sent");
      delay(10);
    }
    Serial.println();
  }

  // get the current time
  unsigned long currentMillis = millis();
  // let's see if we need to send a measurement
  // cater for overflow of currentMillis every 50-odd days
  if (currentMillis < lastSend || currentMillis - lastSend > transmitPeriod) {
    Serial.print("Current time: ");
    Serial.print(currentMillis);
    Serial.print("   lastSend: ");
    Serial.println(lastSend);
    lastSend = currentMillis;

    // read the sensor data
    temperature = sht31.readTemperature();
    humidity = sht31.readHumidity();

    // validate temperature
    if (!isnan(temperature)) {
      // adjust for calibration using interpolation
      float tempOffset = interpolateOffset(temperature, tempOffsets, numTempOffsets);
      temperature += tempOffset;
      Serial.print("Temp *C = ");
      Serial.print(temperature);
      Serial.print("\t\t");
    } else { 
      Serial.println("Failed to read temperature");
      temperature = 0;
    }

    // validate humidity
    if (!isnan(humidity)) {
      // adjust for calibration using interpolation
      float humOffset = interpolateOffset(humidity, humOffsets, numHumOffsets);
      humidity += humOffset;
      Serial.print("Hum. % = ");
      Serial.println(humidity);
    } else { 
      Serial.println("Failed to read humidity");
      humidity = 0;
    }

    // populate our payload
    txTempRhPayload.nodeId = NODEID;
    txTempRhPayload.nodeFunction = SENSORNODE_TEMP_RH;
    txTempRhPayload.temperature = temperature * 100;
    txTempRhPayload.relativeHumidity = humidity * 100;

    // read the battery voltage
    Vanalog = analogRead(VBatPin);
    Serial.print("ADCraw: ");
    Serial.println(Vanalog);
    // Calculate voltage: Internal Ref 1060mV..   VBAT---560k--^---220k---GND
    // Adjusted for actual reading but need more accurate resistors really! - 5% LOL.
    VBat = (Vanalog * 3750) / 1000;
    Serial.print("VBat: ");
    Serial.print(VBat);
    Serial.println("mV");
  
    txTempRhPayload.batteryVoltage = VBat;

    // send the data over radio
    Serial.print("Sending struct (");
    Serial.print(sizeof(txTempRhPayload));
    Serial.print(" bytes) ... ");
    if (radio.sendWithRetry(GATEWAYID, (const void*)(&txTempRhPayload), sizeof(txTempRhPayload))) {
      Serial.print(" ok!");
    } else {
      Serial.print(" nothing...");
    }
    Serial.println();
  }
}