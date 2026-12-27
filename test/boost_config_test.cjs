const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const html = fs.readFileSync(path.join(__dirname, "..", "embed", "config.html"), "utf8");
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];

async function main(inline = false) {
  const rows = [];
  const requests = [];
  const alerts = [];
  let init;
  let rejectSchedule = false;
  let scheduleError = "Invalid schedule: use distinct HH:MM times";
  let discardDuration = false;
  let savedDuration = 4;
  const config = {
    boost_duration: "4", bh_sched_enable: false, bh_start: "22:00", bh_end: "02:00",
    bh2_enable: false, bh2_start: "06:00", bh2_end: "08:00",
  };
  const table = {
    insertRow() {
      const row = { cells: [], insertCell() {
        const cell = {
          children: [],
          appendChild(child) { this.children.push(child); },
          setAttribute() {},
          get firstElementChild() { return this.children[0]; },
          querySelector() { return this.children[0]; },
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
        return { ok: false, text: async () => scheduleError };
      if (url === "/api/config" && !discardDuration) savedDuration = Number(options.body.values.boost_duration);
      return { ok: true };
    }
    if (url === "/api/config") return { json: async () => config };
    if (url === "/timezones") return { json: async () => [] };
    if (url === "/api/grid-sources") return { ok: true, text: async () => ",MQTT" };
    if (url === "/api/router") return { ok: true, json: async () => ({ boost_heat: { duration_hours: savedDuration } }) };
    throw new Error("Unexpected request: " + url);
  };
  const context = vm.createContext({
    document: inline ? { ...document, getElementById() { throw new Error("Inline controls must use their own root"); } } : document,
    fetch, FormData, alert: (message) => alerts.push(message),
    window: { addEventListener(event, callback) { init = callback; } },
    console: { log() {}, error() {} },
    previewRoot: document,
  });
  vm.runInContext(script, context);
  if (inline) {
    await vm.runInContext("initYaSolRConfig(previewRoot)", context);
  } else {
    await init();
  }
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

  const start2 = input("bh2_start");
  const end2 = input("bh2_end");
  const enabled2 = input("bh2_enable");
  assert.equal(start2.type, "time");
  assert.equal(end2.type, "time");
  assert.equal(enabled2.type, "checkbox");
  assert.equal(start2.value, "06:00");
  assert.equal(end2.value, "08:00");
  assert.equal(enabled2.checked, false);

  for (const [element, field, value] of [[start2, "start2", "07:00"], [end2, "end2", "09:00"]]) {
    element.value = value;
    await change(element);
    assert.equal(requests.at(-1).url, "/api/router/boost-heat/schedule");
    assert.deepEqual(requests.at(-1).values, { [field]: value });
    assert.equal(element.dataset.savedValue, value);
    assert.equal(element.disabled, false);
  }
  enabled2.checked = true;
  await change(enabled2);
  assert.deepEqual(requests.at(-1).values, { enabled2: "true" });

  scheduleError = "Invalid schedule: enabled windows must not overlap";
  rejectSchedule = true;
  start2.value = "23:00";
  await change(start2);
  assert.equal(start2.value, "07:00");
  assert.equal(start2.dataset.savedValue, "07:00");
  assert.equal(start2.disabled, false);
  assert.match(alerts.at(-1), /must not overlap/);

  rejectSchedule = false;
  enabled2.checked = false;
  await change(enabled2);
  assert.deepEqual(requests.at(-1).values, { enabled2: "false" });
  rejectSchedule = true;
  enabled2.checked = true;
  await change(enabled2);
  assert.equal(enabled2.checked, false);
  assert.equal(enabled2.dataset.savedValue, "false");
  assert.equal(enabled2.disabled, false);
  assert.match(alerts.at(-1), /must not overlap/);
}

main().then(() => main(true)).catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
