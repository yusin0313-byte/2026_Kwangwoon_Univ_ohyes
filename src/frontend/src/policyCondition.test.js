import test from "node:test";
import assert from "node:assert/strict";

import {
  formatContextCondition,
  parseContextCondition,
  serializeContextCondition
} from "./policyCondition.js";

test("context conditions serialize only positive values", () => {
  const stored = serializeContextCondition(["vpn:on"]);
  assert.equal(stored, "vpn:on");
  assert.deepEqual(parseContextCondition(stored), { values: ["vpn:on"], valid: true });
  assert.equal(formatContextCondition(stored), "VPN on");
});

test("empty or invalid context selections remain X", () => {
  assert.equal(serializeContextCondition([]), "X");
  assert.equal(serializeContextCondition(["!office"]), "X");
  assert.equal(serializeContextCondition(["X"]), "X");
  assert.deepEqual(parseContextCondition("X"), { values: [], valid: true });
});

test("only non-empty positive CSV values are restored", () => {
  for (const value of ["X", "office", "office,guest"]) {
    assert.equal(parseContextCondition(value).valid, true, value);
  }
  for (const value of ["!", "!office", "!office,guest", ",", ",,", "office,", ",office", "office,,guest", "office, !guest", "!office,!guest", "!X"]) {
    assert.deepEqual(parseContextCondition(value), { values: [], valid: false }, value);
    assert.equal(formatContextCondition(value), "잘못된 조건", value);
  }
});
