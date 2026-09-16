import test from "node:test";
import assert from "node:assert/strict";

import {
  normalizeScheduleWeekdays,
  normalizeScheduleForSave,
  parseScheduleWeekdays,
  serializeScheduleWeekdays,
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
  // 분을 안 적은 옛 값은 00분이다 — 시작·끝이 같은 규칙이다
  assert.equal(timeInputValue("9"), "09:00");
  assert.equal(timeInputValue("18"), "18:00");
  assert.deepEqual(normalizeScheduleForSave("9", "18", false), {
    start: "9", end: "18"
  });
});

test("editing a legacy range only normalizes its notation", () => {
  // 18 과 18:00 은 같은 뜻이므로 범위가 줄어들지 않는다
  assert.deepEqual(normalizeScheduleForSave("9", "18", true), {
    start: "09:00", end: "18:00"
  });
});

test("minute level times pass through unchanged", () => {
  assert.equal(timeInputValue("09:15"), "09:15");
  assert.equal(timeInputValue("23:59"), "23:59");
  assert.deepEqual(normalizeScheduleForSave("09:15,22:30", "09:45,06:15", true), {
    start: "09:15,22:30", end: "09:45,06:15"
  });
});

test("malformed times are not shown as a time value", () => {
  for (const value of ["09:60", "24:00", "9:5", "09:", "0915", ""]) {
    assert.equal(timeInputValue(value), "", value);
  }
});
