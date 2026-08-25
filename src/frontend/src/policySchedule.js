import { EMPTY_CONTEXT_VALUE } from "./policyCondition.js";

export const splitTimeValue = (value) => {
  if (!value || value === EMPTY_CONTEXT_VALUE) return [];
  return value.split(",").map((item) => item.trim()).filter(Boolean);
};

export const parseScheduleWeekdays = (value) => {
  const text = String(value || EMPTY_CONTEXT_VALUE).trim();
  const negated = text.startsWith("!");
  const valuesText = negated ? text.slice(1).trim() : text;
  if (valuesText.toUpperCase() === EMPTY_CONTEXT_VALUE) {
    return { days: [], negated };
  }
  const days = valuesText.split(",").map((item) => item.trim())
    .filter((item) => /^[1-7]$/.test(item));
  return { days, negated };
};

export const hasScheduleRestriction = (startValue, endValue, weekdays) => (
  splitTimeValue(startValue).length > 0 || splitTimeValue(endValue).length > 0 ||
  parseScheduleWeekdays(weekdays).days.length > 0
);

export const serializeScheduleWeekdays = (days, negated, hasRestriction) => {
  const normalizedDays = [...new Set(days.map(String).filter((day) => /^[1-7]$/.test(day)))].sort();
  if (!hasRestriction) return EMPTY_CONTEXT_VALUE;
  const value = normalizedDays.length ? normalizedDays.join(",") : EMPTY_CONTEXT_VALUE;
  return negated ? `!${value}` : value;
};

export const normalizeScheduleWeekdays = (weekdays, startValue, endValue) => {
  const { days, negated } = parseScheduleWeekdays(weekdays);
  return serializeScheduleWeekdays(days, negated, hasScheduleRestriction(startValue, endValue, weekdays));
};

export const isLegacyHour = (value) => /^\d{1,2}$/.test(String(value || "").trim());

export const timeInputValue = (value, isEnd) => {
  const text = String(value || "").trim();
  if (/^\d{2}:\d{2}$/.test(text)) return text;
  if (isLegacyHour(text)) {
    const hour = Number(text);
    if (hour >= 0 && hour <= 23) return `${String(hour).padStart(2, "0")}:${isEnd ? "59" : "00"}`;
  }
  return "";
};

export const pickerTimeParts = (value, isEnd) => {
  const time = timeInputValue(value, isEnd);
  if (!/^\d{2}:\d{2}$/.test(time)) {
    return { period: "", hour: "", minute: "" };
  }
  const hour24 = Number(time.slice(0, 2));
  return {
    period: hour24 < 12 ? "AM" : "PM",
    hour: String(hour24 % 12 || 12),
    minute: time.slice(3, 5)
  };
};

export const serializePickerTime = ({ period, hour, minute }) => {
  if (!period || !hour || !minute) return "";
  const hour12 = Number(hour);
  if (!Number.isInteger(hour12) || hour12 < 1 || hour12 > 12 || !["00", "30"].includes(minute)) {
    return "";
  }
  const hour24 = (hour12 % 12) + (period === "PM" ? 12 : 0);
  return `${String(hour24).padStart(2, "0")}:${minute}`;
};

const newPolicyTime = (value, isEnd) => {
  const text = String(value || "").trim();
  if (isLegacyHour(text)) return `${String(Number(text)).padStart(2, "0")}:${isEnd ? "30" : "00"}`;
  /* :59 is a legacy display value and must not be persisted as a new rule. */
  return isEnd && /^\d{2}:59$/.test(text) ? `${text.slice(0, 3)}30` : text;
};

export const convertLegacyRange = (range) => ({
  start: newPolicyTime(range.start, false),
  end: newPolicyTime(range.end, true)
});

export const normalizeScheduleForSave = (startValue, endValue, timeModified) => {
  if (!timeModified) {
    return {
      start: startValue || EMPTY_CONTEXT_VALUE,
      end: endValue || EMPTY_CONTEXT_VALUE
    };
  }
  const normalize = (value, isEnd) => splitTimeValue(value)
    .map((time) => newPolicyTime(time, isEnd))
    .join(",") || EMPTY_CONTEXT_VALUE;
  return { start: normalize(startValue, false), end: normalize(endValue, true) };
};
