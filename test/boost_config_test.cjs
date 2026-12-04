const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const html = fs.readFileSync(path.join(__dirname, "..", "embed", "config.html"), "utf8");
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];

async function main() {
  const rows = [];
  const requests = [];
  const alerts = [];
  let init;
  let rejectSchedule = false;
  let discardDuration = false;
  let savedDuration = 4;
  const config = { boost_duration: "4", bh_sched_enable: false, bh_start: "22:00", bh_end: "02:00" };
  const table = {
    insertRow() {
      const row = { cells: [], insertCell() {
        const cell = {
          children: [],
          appendChild(child) { this.children.push(child); },
          setAttribute() {},
          get firstElementChild() { return this.children[0]; },
        };
        this.cells.push(cell);
        return cell;
      } };
      rows.push(row);
      return row;
    },
  };
  const document = {
    getElementById(id) { return id === "config-table" ? table : { addEventListener() {} }; },
    createElement(tag) {
      return {
        tag, children: [], attributes: {}, dataset: {}, listeners: {}, checked: false,
        setAttribute(key, value) {
          this.attributes[key] = value;
          if (key === "type" || key === "value") this[key] = String(value);
          if (key === "checked") this.checked = true;
        },
        getAttribute(key) { return this.attributes[key]; },
        appendChild(child) { this.children.push(child); },
        addEventListener(event, callback) { this.listeners[event] = callback; },
        reportValidity() {
          if (this.required && !this.value) return false;
          if (this.type === "number") {
            const value = Number(this.value);
            return Number.isInteger(value) && value >= Number(this.attributes.min) && value <= Number(this.attributes.max);
          }
          return true;
        },
      };
    },
  };
  class FormData {
    constructor() { this.values = {}; }
    append(key, value) { this.values[key] = value; }
  }
  const fetch = async (url, options) => {
    if (options) {
      requests.push({ url, values: options.body.values });
      if (url === "/api/router/boost-heat/schedule" && rejectSchedule)
        return { ok: false, text: async () => "Invalid schedule: use distinct HH:MM times" };
      if (url === "/api/config" && !discardDuration) savedDuration = Number(options.body.values.boost_duration);
      return { ok: true };
    }
    if (url === "/api/config") return { json: async () => config };
    if (url === "/timezones") return { json: async () => [] };
    if (url === "/api/grid-sources") return { ok: true, text: async () => ",MQTT" };
    if (url === "/api/router") return { ok: true, json: async () => ({ boost_heat: { duration_hours: savedDuration } }) };
    throw new Error("Unexpected request: " + url);
  };
  vm.runInNewContext(script, {
    document, fetch, FormData, alert: (message) => alerts.push(message),
    window: { addEventListener(event, callback) { init = callback; } },
    console: { log() {}, error() {} },
  });
  await init();
  await new Promise((resolve) => setImmediate(resolve));

  const input = (key) => rows.find((row) => row.cells[0].innerHTML === key).cells[1].firstElementChild;
  const change = (element) => element.listeners.change({ target: element });
  const duration = input("boost_duration");
  assert.equal(duration.type, "number");
  assert.equal(duration.attributes.min, "1");
  assert.equal(duration.attributes.max, "24");
  assert.equal(input("bh_start").type, "time");
  assert.equal(input("bh_end").type, "time");
  assert.equal(input("bh_sched_enable").type, "checkbox");

  duration.value = "8";
  await change(duration);
  assert.equal(requests.at(-1).values.boost_duration, "8");
  assert.equal(duration.dataset.savedValue, "8");
  const requestCount = requests.length;
  duration.value = "25";
  await change(duration);
  assert.equal(duration.value, "8");
  assert.equal(requests.length, requestCount);
  assert.match(alerts.at(-1), /valid Boost Heat setting/);
  discardDuration = true;
  duration.value = "12";
  await change(duration);
  assert.equal(duration.value, "8");
  assert.match(alerts.at(-1), /Duration was not saved/);

  const start = input("bh_start");
  start.value = "21:30";
  await change(start);
  assert.equal(requests.at(-1).url, "/api/router/boost-heat/schedule");
  assert.equal(requests.at(-1).values.start, "21:30");
  assert.equal(start.dataset.savedValue, "21:30");
  rejectSchedule = true;
  start.value = "02:00";
  await change(start);
  assert.equal(start.value, "21:30");
  assert.match(alerts.at(-1), /distinct HH:MM/);

  rejectSchedule = false;
  const end = input("bh_end");
  end.value = "03:00";
  await change(end);
  assert.equal(requests.at(-1).values.end, "03:00");

  const enabled = input("bh_sched_enable");
  enabled.checked = true;
  await change(enabled);
  assert.equal(requests.at(-1).values.enabled, "true");
  enabled.checked = false;
  await change(enabled);
  assert.equal(requests.at(-1).values.enabled, "false");
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
