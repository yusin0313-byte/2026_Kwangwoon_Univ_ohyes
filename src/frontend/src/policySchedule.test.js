import test from "node:test";
import assert from "node:assert/strict";

import {
  convertLegacyRange,
  normalizeScheduleForSave,
  timeInputValue
} from "./policySchedule.js";

test("unchanged legacy schedule preserves its serialized hour strings", () => {
  assert.equal(timeInputValue("9", false), "09:00");
  assert.equal(timeInputValue("18", true), "18:59");
  assert.deepEqual(normalizeScheduleForSave("9", "18", false), {
    start: "9", end: "18"
  });
});

test("editing a legacy range converts it to a visible half-hour schedule", () => {
  const converted = convertLegacyRange({ start: "9", end: "18" });
  assert.deepEqual(converted, { start: "09:00", end: "18:30" });
  assert.deepEqual(normalizeScheduleForSave(converted.start, converted.end, true), converted);
  assert.equal(timeInputValue(converted.end, true), "18:30");
});
