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

test("weekdays serialize and restore only positive values", () => {
  assert.equal(serializeScheduleWeekdays(["1", "2", "3", "4", "5"]), "1,2,3,4,5");
  assert.deepEqual(parseScheduleWeekdays("1,2,3,4,5"), {
    days: ["1", "2", "3", "4", "5"], valid: true
  });
  assert.equal(serializeScheduleWeekdays([]), "X");
});

test("negated or malformed weekdays are not restored as valid schedules", () => {
  for (const value of ["!1", "!1,2", "!X", "1,"]) {
    assert.deepEqual(parseScheduleWeekdays(value), { days: [], valid: false }, value);
    assert.equal(normalizeScheduleWeekdays(value, "09:00", "18:00"), "X", value);
  }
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
