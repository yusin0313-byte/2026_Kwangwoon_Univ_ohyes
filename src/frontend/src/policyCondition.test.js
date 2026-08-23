import test from "node:test";
import assert from "node:assert/strict";

import {
  formatContextCondition,
  parseContextCondition,
  serializeContextCondition
} from "./policyCondition.js";

test("negative context condition saves with ! and restores its selected values", () => {
  const stored = serializeContextCondition(["vpn:on"], true);
  assert.equal(stored, "!vpn:on");
  assert.deepEqual(parseContextCondition(stored), { values: ["vpn:on"], negated: true, valid: true });
  assert.equal(formatContextCondition(stored), "VPN on 아님");
});

test("empty selection remains X even if the mismatch control was selected", () => {
  assert.equal(serializeContextCondition([], true), "X");
  assert.equal(serializeContextCondition(["!office"], false), "X");
  assert.equal(serializeContextCondition(["X"], true), "X");
  assert.deepEqual(parseContextCondition("X"), { values: [], negated: false, valid: true });
});

test("only non-empty positive or field-wide negative CSV values are restored", () => {
  for (const value of ["X", "office", "office,guest", "!office", "!office,guest"]) {
    assert.equal(parseContextCondition(value).valid, true, value);
  }
  for (const value of ["!", ",", ",,", "office,", ",office", "office,,guest", "office, !guest", "!office,!guest", "!X"]) {
    assert.deepEqual(parseContextCondition(value), { values: [], negated: false, valid: false }, value);
    assert.equal(formatContextCondition(value), "잘못된 조건", value);
  }
});
