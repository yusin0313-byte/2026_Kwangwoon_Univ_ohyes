import test from "node:test";
import assert from "node:assert/strict";

import {
  clampMinK,
  defaultMinK,
  formatWifiCondition,
  hasNoMargin,
  isLocallyAdministered,
  normalizeWifiForSave,
  physicalApCount,
  serializeWifiCondition,
  splitWifiCondition
} from "./wifiCondition.js";

// 1e:.. 는 로컬 관리 MAC, 58:86:94:00:00:a1/a2 는 같은 기기
const A1 = "58:86:94:00:00:a1";
const A2 = "58:86:94:00:00:a2";
const B = "64:e5:99:30:77:fa";
const C = "88:36:6c:45:d3:d8";
const D = "00:08:9f:19:be:60";
const LA = "1e:39:29:21:55:d3";

test("locally administered bit", () => {
  assert.equal(isLocallyAdministered(LA), true);
  assert.equal(isLocallyAdministered("AA:BB:CC:DD:EE:FF"), true);
  assert.equal(isLocallyAdministered(B), false);
  assert.equal(isLocallyAdministered("zz:00"), true);
});

test("physical AP count merges same device and skips locally administered", () => {
  assert.equal(physicalApCount([A1, A2, B, LA]), 2);
  assert.equal(physicalApCount([LA]), 0);
});

test("default K leaves a margin of one when it can", () => {
  // n=2 는 K=1 이면 OR 이 되므로 2 (여유 0) — UI 가 경고한다
  assert.deepEqual([1, 2, 3, 4, 5, 10].map(defaultMinK), [1, 2, 2, 3, 3, 3]);
  assert.equal(clampMinK(5, 2), 2);
  assert.equal(clampMinK(0, 2), 1);
});

test("no-margin warning", () => {
  assert.equal(hasNoMargin(3, 3), true);
  assert.equal(hasNoMargin(2, 3), false);
  assert.equal(hasNoMargin(2, 2), true);
  assert.equal(hasNoMargin(1, 0), false);
});

test("serialize puts min token first and X when empty", () => {
  assert.equal(serializeWifiCondition([], 3), "X");
  assert.equal(serializeWifiCondition([A1, B, C, D], 3), `min3,${A1},${B},${C},${D}`);
  assert.equal(serializeWifiCondition([A1, A2], 3), `min1,${A1},${A2}`);
});

test("split reads token and rejects malformed tokens", () => {
  assert.deepEqual(splitWifiCondition(`min2,${A1},${B}`), { k: 2, bssids: [A1, B], valid: true });
  assert.deepEqual(splitWifiCondition(`${A1},${B}`), { k: 0, bssids: [A1, B], valid: true });
  assert.deepEqual(splitWifiCondition("X"), { k: 0, bssids: [], valid: true });
  for (const value of [`min0,${B}`, `min17,${B}`, `minX,${B}`, `${B},min1`, "min1"]) {
    assert.equal(splitWifiCondition(value).valid, false, value);
  }
});

test("saving a legacy OR value converts it to K-of-N", () => {
  assert.equal(normalizeWifiForSave(`${A1},${B},${C},${D}`), `min3,${A1},${B},${C},${D}`);
  assert.equal(normalizeWifiForSave(`min2,${A1},${B}`), `min2,${A1},${B}`);
  assert.equal(normalizeWifiForSave("X"), "X");
});

test("format shows K", () => {
  assert.equal(formatWifiCondition(`min2,${A1},${B}`), `AP 2대 이상 · ${A1}, ${B}`);
  assert.equal(formatWifiCondition(`${A1}`), A1);
  assert.equal(formatWifiCondition("min0,x"), "잘못된 조건");
});
