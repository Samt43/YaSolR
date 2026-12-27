const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const html = fs.readFileSync(path.join(__dirname, "..", "embed", "config.html"), "utf8");
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];

async function render(sources, ok = true, apMode = false) {
  const rows = [];
  let init;
  const table = {
    insertRow() {
      const row = { cells: [], insertCell() {
        const cell = { children: [], appendChild(child) { this.children.push(child); }, setAttribute() {}, querySelector() { return this.children[0]; } };
        this.cells.push(cell);
        return cell;
      } };
      rows.push(row);
      return row;
    },
  };
  const document = {
    getElementById(id) {
      return id === "config-table" ? table : { addEventListener() {} };
    },
    createElement(tag) {
      return {
        tag, children: [], attributes: {},
        setAttribute(key, value) { this.attributes[key] = value; },
        getAttribute(key) { return this.attributes[key]; },
        appendChild(child) { this.children.push(child); },
        addEventListener() {},
      };
    },
  };
  const fetch = async (url) => {
    if (url === "/api/config") return { json: async () => ({ grid_source: "F1ATB ESP-NOW", ap_mode_enable: apMode }) };
    if (url === "/timezones") return { json: async () => [] };
    if (url === "/api/grid-sources") return { ok, text: async () => sources };
    throw new Error("Unexpected request: " + url);
  };
  vm.runInNewContext(script, {
    document, fetch, window: { addEventListener(event, callback) { init = callback; } },
    console: { log() {}, error() {} },
  });
  await init();
  await new Promise((resolve) => setImmediate(resolve));
  return rows;
}

(async () => {
  const rows = await render(",MQTT,F1ATB ESP-NOW");
  const gridRow = rows.find((row) => row.cells[0].innerHTML === "grid_source");
  const select = gridRow.cells[1].children[0];
  assert.deepEqual(select.children.map((option) => option.attributes.value), ["", "MQTT", "F1ATB ESP-NOW"]);
  assert.equal(select.children[2].attributes.selected, "selected");

  const apRow = rows.find((row) => row.cells[0].innerHTML === "ap_mode_enable");
  assert.equal(apRow.cells[1].children[0].attributes.checked, undefined);
  const enabledRows = await render(",MQTT,F1ATB ESP-NOW", true, true);
  const enabledApRow = enabledRows.find((row) => row.cells[0].innerHTML === "ap_mode_enable");
  assert.equal(enabledApRow.cells[1].children[0].attributes.checked, "checked");
  const legacyRows = await render(",MQTT,F1ATB ESP-NOW", true, "true");
  const legacyApRow = legacyRows.find((row) => row.cells[0].innerHTML === "ap_mode_enable");
  assert.equal(legacyApRow.cells[1].children[0].attributes.checked, "checked");

  const failedRows = await render("", false);
  assert.match(failedRows[0].cells[0].textContent, /Unable to load grid sources/);
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
