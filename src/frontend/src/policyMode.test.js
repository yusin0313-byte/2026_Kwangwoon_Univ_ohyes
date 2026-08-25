import test from "node:test";
import assert from "node:assert/strict";
import {
  hasConfiguredPolicyCondition,
  hasNegatedContextCondition,
  normalizePolicyMode,
  POLICY_MODE_MATCH,
  POLICY_MODE_MISMATCH
} from "./policyMode.js";

const emptyPolicy = {
  start: "X", end: "X", weekdays: "X",
  wifi: "X", bt: "X", process: "X", network: "X", device: "X"
};

test("mismatch mode requires a real schedule or context condition", () => {
  assert.equal(hasConfiguredPolicyCondition(emptyPolicy), false);
  assert.equal(hasConfiguredPolicyCondition({ ...emptyPolicy, wifi: "office" }), true);
  assert.equal(hasConfiguredPolicyCondition({ ...emptyPolicy, start: "09:00", end: "18:00" }), true);
});

test("stored negated context conditions restore advanced settings and modes default safely", () => {
  assert.equal(hasNegatedContextCondition({ ...emptyPolicy, network: "!vpn:on" }), true);
  assert.equal(hasNegatedContextCondition(emptyPolicy), false);
  assert.equal(normalizePolicyMode("mismatch"), POLICY_MODE_MISMATCH);
  assert.equal(normalizePolicyMode("legacy"), POLICY_MODE_MATCH);
});
