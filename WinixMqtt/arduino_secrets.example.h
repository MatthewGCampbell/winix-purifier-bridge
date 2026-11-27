// Copy this file to arduino_secrets.h and fill it in. arduino_secrets.h is git-ignored.
#define SECRET_SSID       "your-wifi-name"     // leave as-is for USB-serial test mode (no WiFi)
#define SECRET_PASS       "your-wifi-password"
#define SECRET_MQTT_HOST  "192.168.0.x"        // MQTT broker (Home Assistant / Mosquitto)
#define SECRET_MQTT_PORT  1883
#define SECRET_MQTT_USER  "mqtt-user"
#define SECRET_MQTT_PASS  "mqtt-password"
#define SECRET_OTA_PASS   "choose-a-password"  // password for uploads over WiFi (ArduinoOTA)
