const fs = require("fs");
const path = require("path");

const packageRoot = path.resolve(__dirname, "..");
const files = [
  {
    path: path.join(packageRoot, "node_modules", "miniprogram-mqtt", "lib", "mqtt.js"),
    replacements: [
      ["reject(err)", "reject(error)"],
    ],
  },
  {
    path: path.join(packageRoot, "node_modules", "miniprogram-mqtt", "lib", "paho-mqtt.js"),
    replacements: [
      [
        "wx.connectSocket({\n      \turl: wsurl\n      });",
        "wx.connectSocket({\n      \turl: wsurl,\n        protocols: [\"mqtt\"]\n      });",
      ],
    ],
  },
  {
    path: path.join(packageRoot, "node_modules", "miniprogram-mqtt", "dist", "mqtt.js"),
    replacements: [
      ["a.onFailure=function(e){console.log(e),n(err)}", "a.onFailure=function(e){console.log(e),n(e)}"],
      ["e.connectSocket({url:t})", "e.connectSocket({url:t,protocols:[\"mqtt\"]})"],
    ],
  },
  {
    path: path.join(packageRoot, "miniprogram_npm", "miniprogram-mqtt", "index.js"),
    replacements: [
      ["a.onFailure=function(e){console.log(e),n(err)}", "a.onFailure=function(e){console.log(e),n(e)}"],
      ["e.connectSocket({url:t})", "e.connectSocket({url:t,protocols:[\"mqtt\"]})"],
    ],
  },
  {
    path: path.join(packageRoot, "miniprogram_npm", "miniprogram-mqtt", "index.js.map"),
    replacements: [
      ["a.onFailure=function(e){console.log(e),n(err)}", "a.onFailure=function(e){console.log(e),n(e)}"],
      ["e.connectSocket({url:t})", "e.connectSocket({url:t,protocols:[\"mqtt\"]})"],
    ],
  },
];

for (const file of files) {
  if (!fs.existsSync(file.path)) {
    console.warn(`[patch-miniprogram-mqtt] skip missing file: ${file.path}`);
    continue;
  }

  let text = fs.readFileSync(file.path, "utf8");
  let changed = false;

  for (const [from, to] of file.replacements) {
    if (text.includes(from)) {
      text = text.replace(from, to);
      changed = true;
    }
  }

  if (changed) {
    fs.writeFileSync(file.path, text);
    console.log(`[patch-miniprogram-mqtt] patched: ${file.path}`);
  } else {
    console.log(`[patch-miniprogram-mqtt] already patched: ${file.path}`);
  }
}
