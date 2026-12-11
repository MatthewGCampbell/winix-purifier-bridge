// Copy to panel-config.js (git-ignored) so control-panel.html knows which broker to use.
// The broker needs an MQTT-over-WebSockets listener (Home Assistant's Mosquitto add-on: port 1884).
window.WINIX_BROKER = {
  url: "ws://192.168.0.x:1884",
  username: "mqtt-user",
  password: "mqtt-password",
};
