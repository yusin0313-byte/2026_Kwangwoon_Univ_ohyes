import test from "node:test";
import assert from "node:assert/strict";

import {
  convertLegacyRange,
  normalizeScheduleWeekdays,
  normalizeScheduleForSave,
  parseScheduleWeekdays,
  pickerTimeParts,
  serializeScheduleWeekdays,
  serializePickerTime,
  timeInputValue
} from "./policySchedule.js";

test("schedule mismatch mode serializes and restores weekday prefixes", () => {
  assert.equal(serializeScheduleWeekdays(["1", "2", "3", "4", "5"], true, true), "!1,2,3,4,5");
  assert.deepEqual(parseScheduleWeekdays("!1,2,3,4,5"), {
    days: ["1", "2", "3", "4", "5"], negated: true
  });
  assert.equal(serializeScheduleWeekdays([], true, true), "!X");
  assert.deepEqual(parseScheduleWeekdays("!X"), { days: [], negated: true });
});

test("an unrestricted schedule clears mismatch mode back to X", () => {
  assert.equal(normalizeScheduleWeekdays("!X", "X", "X"), "X");
  assert.equal(normalizeScheduleWeekdays("!X", "09:00", "18:00"), "!X");
});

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

test("click picker serializes AM/PM values as 24-hour half-hour times", () => {
  assert.deepEqual(pickerTimeParts("09:30", false), { period: "AM", hour: "9", minute: "30" });
  assert.deepEqual(pickerTimeParts("18:00", true), { period: "PM", hour: "6", minute: "00" });
  assert.equal(serializePickerTime({ period: "AM", hour: "9", minute: "30" }), "09:30");
  assert.equal(serializePickerTime({ period: "PM", hour: "6", minute: "00" }), "18:00");
});
