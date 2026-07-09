let Mqtt = null;

try {
  Mqtt = require("miniprogram-mqtt");
} catch (err) {
  console.error("MQTT package is not ready. Run npm install and Build NPM in WeChat DevTools.", err);
}

const MQTT_CONFIG = {
  host: "v37f3096.ala.cn-hangzhou.emqxsl.cn",
  port: 8084,
  username: "mini-fishery-001",
  password: "CHANGE_ME",
  topicPrefix: "fisheries/fishery-001",
};

function formatNumber(value, decimals = 1) {
  const n = Number(value);
  if (!Number.isFinite(n)) {
    return "--";
  }
  return n.toFixed(decimals);
}

function formatUptime(ms) {
  const total = Math.floor(Number(ms || 0) / 1000);
  const h = Math.floor(total / 3600);
  const m = Math.floor((total % 3600) / 60);
  const s = total % 60;
  return `${String(h).padStart(2, "0")}:${String(m).padStart(2, "0")}:${String(s).padStart(2, "0")}`;
}

function nowText() {
  const d = new Date();
  return `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}:${String(d.getSeconds()).padStart(2, "0")}`;
}

function errorToText(err) {
  if (!err) {
    return "unknown error";
  }
  if (typeof err === "string") {
    return err;
  }
  try {
    return err.errorMessage || err.errMsg || err.message || JSON.stringify(err);
  } catch (stringifyError) {
    return String(err);
  }
}

Page({
  data: {
    connected: false,
    connecting: false,
    connectionClass: "bad",
    connectionText: "MQTT OFF",
    temperatureC: "--",
    dissolvedOxygen: "--",
    waterLevel: "unknown",
    waterLevelClass: "good-text",
    waterLevelHint: "Pump allowed",
    airOn: false,
    waterOn: false,
    airStatusText: "Stopped",
    waterStatusText: "Stopped",
    autoMode: true,
    modeClass: "good-text",
    modeText: "AUTO",
    autoModeClass: "active",
    manualModeClass: "",
    lowOxygenAlarm: false,
    oxygenHintClass: "",
    oxygenHintText: "Normal range",
    tempLowAlarm: false,
    tempHighAlarm: false,
    tempStatusText: "Sensor OK",
    sensorInvalid: false,
    sensorStatusText: "Sensors online",
    oxygenTagClass: "normal",
    oxygenTagText: "OK",
    waterTagClass: "normal",
    waterTagText: "OK",
    tempTagClass: "normal",
    tempTagText: "OK",
    sensorTagClass: "normal",
    sensorTagText: "OK",
    uptime: "--",
    wifiRssi: "--",
    freeHeap: "--",
    freePsram: "--",
    lastAgentSummary: "No AI diagnosis yet.",
    lastEvent: "No events yet.",
    lastAck: "No command ACK yet.",
    lastUpdate: "--",
  },

  client: null,
  latestState: null,

  onLoad() {
    this.connectMqtt();
  },

  onUnload() {
    this.disconnectMqtt();
  },

  connectMqtt() {
    if (!Mqtt) {
      wx.showToast({
        title: "Run Build NPM first",
        icon: "none",
      });
      return;
    }
    if (!MQTT_CONFIG.username || MQTT_CONFIG.password === "CHANGE_ME") {
      wx.showToast({
        title: "Set EMQX username/password",
        icon: "none",
      });
      return;
    }
    if (this.client) {
      return;
    }

    this.setConnectionState(false, true);
    const client = new Mqtt({
      host: MQTT_CONFIG.host,
      port: MQTT_CONFIG.port,
      userName: MQTT_CONFIG.username,
      password: MQTT_CONFIG.password,
      useSSL: true,
      cleanSession: true,
      reconnect: true,
      keepAliveInterval: 60,
      timeout: 8,
      mqttVersion: 4,
    });

    this.client = client;

    client.setOnConnectionLost((response) => {
      console.warn("MQTT connection lost:", errorToText(response), response);
      this.setConnectionState(false, false);
    });

    client.init().then(() => {
      this.setConnectionState(true, false);
      wx.showToast({ title: "MQTT connected", icon: "none" });
      this.subscribeTopics();
    }).catch((err) => {
      const message = errorToText(err);
      console.error("MQTT connect failed:", message, err);
      this.client = null;
      this.setConnectionState(false, false);
      wx.showToast({
        title: message,
        icon: "none",
      });
    });
  },

  setConnectionState(connected, connecting) {
    this.setData({
      connected,
      connecting,
      connectionClass: connected ? "ok" : "bad",
      connectionText: connected ? "MQTT ON" : (connecting ? "CONNECTING" : "MQTT OFF"),
    });
  },

  disconnectMqtt() {
    if (this.client) {
      const rawClient = this.client.globalData && this.client.globalData.client;
      if (rawClient && rawClient.isConnected && rawClient.isConnected()) {
        rawClient.disconnect();
      }
      this.client = null;
    }
    this.setConnectionState(false, false);
  },

  isMqttConnected() {
    const rawClient = this.client && this.client.globalData && this.client.globalData.client;
    return !!(rawClient && rawClient.isConnected && rawClient.isConnected());
  },

  subscribeTopics() {
    const prefix = MQTT_CONFIG.topicPrefix;
    const topics = [
      `${prefix}/state`,
      `${prefix}/event`,
      `${prefix}/cmd_ack`,
      `${prefix}/agent/history`,
    ];

    topics.forEach((topic) => {
      this.client.setOnMessageArrived(topic, (msg) => {
        const topicName = msg.topic || msg.destinationName || topic;
        this.handleMqttMessage(topicName, msg.payloadString || "");
      });
      this.client.subscribe(topic, { qos: 0 });
    });
  },

  handleMqttMessage(topic, payload) {
    let data = null;
    const text = typeof payload === "string" ? payload : payload.toString();
    try {
      data = JSON.parse(text);
    } catch (err) {
      console.warn("Invalid MQTT JSON:", topic, text);
      return;
    }

    if (topic === `${MQTT_CONFIG.topicPrefix}/state`) {
      this.applyState(data);
    } else if (topic === `${MQTT_CONFIG.topicPrefix}/event`) {
      this.setData({
        lastEvent: `${data.type || "event"}: ${data.message || ""}`,
      });
    } else if (topic === `${MQTT_CONFIG.topicPrefix}/cmd_ack`) {
      this.applyCommandAck(data);
    } else if (topic === `${MQTT_CONFIG.topicPrefix}/agent/history`) {
      this.setData({
        lastAgentSummary: data.summary || data.message || "AI diagnosis updated.",
      });
    }
  },

  applyState(state) {
    this.latestState = state;
    const sensorInvalid = !state.temperature_valid || !state.ads_ok;
    const waterLow = state.water_level === "low";
    const tempAlarm = !!state.temp_low_alarm || !!state.temp_high_alarm;
    const lowOxygenAlarm = !!state.low_oxygen_alarm;
    this.setData({
      temperatureC: formatNumber(state.temperature_c, 1),
      dissolvedOxygen: formatNumber(state.dissolved_oxygen_mg_l, 1),
      waterLevel: state.water_level || "unknown",
      waterLevelClass: waterLow ? "alarm-text" : "good-text",
      waterLevelHint: waterLow ? "Water pump protected" : "Pump allowed",
      airOn: !!state.air_on,
      waterOn: !!state.water_on,
      airStatusText: state.air_on ? "Running" : "Stopped",
      waterStatusText: waterLow ? "Blocked by low water" : (state.water_on ? "Running" : "Stopped"),
      autoMode: !!state.auto_mode,
      modeClass: state.auto_mode ? "good-text" : "",
      modeText: state.auto_mode ? "AUTO" : "MANUAL",
      autoModeClass: state.auto_mode ? "active" : "",
      manualModeClass: state.auto_mode ? "" : "active",
      lowOxygenAlarm,
      oxygenHintClass: lowOxygenAlarm ? "alarm-text" : "",
      oxygenHintText: lowOxygenAlarm ? "Low oxygen alarm" : "Normal range",
      tempLowAlarm: !!state.temp_low_alarm,
      tempHighAlarm: !!state.temp_high_alarm,
      tempStatusText: tempAlarm ? "Temperature alarm" : "Sensor OK",
      sensorInvalid,
      sensorStatusText: sensorInvalid ? "Sensor invalid" : "Sensors online",
      oxygenTagClass: lowOxygenAlarm ? "danger" : "normal",
      oxygenTagText: lowOxygenAlarm ? "LOW" : "OK",
      waterTagClass: waterLow ? "danger" : "normal",
      waterTagText: waterLow ? "LOW" : "OK",
      tempTagClass: tempAlarm ? "danger" : "normal",
      tempTagText: tempAlarm ? "ALARM" : "OK",
      sensorTagClass: sensorInvalid ? "danger" : "normal",
      sensorTagText: sensorInvalid ? "ERR" : "OK",
      uptime: formatUptime(state.uptime_ms),
      wifiRssi: Number.isFinite(Number(state.wifi_rssi)) ? `${state.wifi_rssi} dBm` : "--",
      freeHeap: Number.isFinite(Number(state.free_heap)) ? `${Math.round(state.free_heap / 1024)} KB` : "--",
      freePsram: Number.isFinite(Number(state.free_psram)) ? `${Math.round(state.free_psram / 1024)} KB` : "--",
      lastUpdate: nowText(),
    });
  },

  applyCommandAck(ack) {
    const ok = !!ack.ok;
    const reason = ack.reason || ack.error || "";
    this.setData({
      lastAck: `${ok ? "OK" : "REJECTED"}: ${reason || ack.request_id || "command ack"}`,
    });
    if ("air_on" in ack || "water_on" in ack) {
      this.setData({
        airOn: !!ack.air_on,
        waterOn: !!ack.water_on,
        airStatusText: ack.air_on ? "Running" : "Stopped",
        waterStatusText: ack.water_on ? "Running" : "Stopped",
      });
    } else if (this.latestState) {
      this.applyState(this.latestState);
    }
    wx.showToast({
      title: ok ? "Command accepted" : (reason || "Command rejected"),
      icon: "none",
      duration: 1500,
    });
  },

  publishCommand(command) {
    if (!this.isMqttConnected()) {
      wx.showToast({ title: "MQTT disconnected", icon: "none" });
      if (this.latestState) {
        this.applyState(this.latestState);
      }
      return;
    }

    const payload = {
      request_id: `mp-${Date.now()}`,
      source: "mini_program",
      reason: "mini program manual control",
      ...command,
    };
    try {
      this.client.publish(`${MQTT_CONFIG.topicPrefix}/cmd`, JSON.stringify(payload), 0, false);
    } catch (err) {
      console.error("Publish command failed:", err);
      wx.showToast({ title: "Publish failed", icon: "none" });
    }
  },

  onAirSwitch(event) {
    const on = event.detail.value;
    this.publishCommand({ target: "air", on });
  },

  onWaterSwitch(event) {
    const on = event.detail.value;
    this.publishCommand({ target: "water", on });
  },

  setAutoMode() {
    this.publishCommand({ mode: "auto" });
  },

  setManualMode() {
    this.publishCommand({ mode: "manual" });
  },

  reconnect() {
    this.disconnectMqtt();
    setTimeout(() => this.connectMqtt(), 200);
  },
});
