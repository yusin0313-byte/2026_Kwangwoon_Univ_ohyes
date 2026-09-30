import { EMPTY_CONTEXT_VALUE } from "./policyCondition.js";

export const splitTimeValue = (value) => {
  if (!value || value === EMPTY_CONTEXT_VALUE) return [];
  return value.split(",").map((item) => item.trim()).filter(Boolean);
};

export const parseScheduleWeekdays = (value) => {
  const text = String(value || EMPTY_CONTEXT_VALUE).trim();
  if (text.toUpperCase() === EMPTY_CONTEXT_VALUE) {
    return { days: [], valid: true };
  }
  const days = text.split(",").map((item) => item.trim());
  const valid = days.length > 0 && days.every((item) => /^[1-7]$/.test(item));
  return valid ? { days, valid: true } : { days: [], valid: false };
};

export const hasScheduleRestriction = (startValue, endValue, weekdays) => (
  splitTimeValue(startValue).length > 0 || splitTimeValue(endValue).length > 0 ||
  parseScheduleWeekdays(weekdays).days.length > 0
);

export const serializeScheduleWeekdays = (days) => {
  const normalizedDays = [...new Set(days.map(String).filter((day) => /^[1-7]$/.test(day)))].sort();
  return normalizedDays.length ? normalizedDays.join(",") : EMPTY_CONTEXT_VALUE;
};

export const normalizeScheduleWeekdays = (weekdays, startValue, endValue) => {
  const { days, valid } = parseScheduleWeekdays(weekdays);
  return valid ? serializeScheduleWeekdays(days) : EMPTY_CONTEXT_VALUE;
};

/* 분이 없는 옛 저장값("9", "18")인지. 새 정책은 항상 HH:MM 으로 저장된다. */
export const isLegacyHour = (value) => /^\d{1,2}$/.test(String(value || "").trim());

/* 화면에 보여줄 HH:MM. 분을 안 적은 옛 값은 00분이다 — 시작·끝이 같은 규칙이다. */
export const timeInputValue = (value) => {
  const text = String(value || "").trim();
  const parts = /^(\d{2}):(\d{2})$/.exec(text);
  if (parts) {
    // 형식만 맞고 값이 범위를 벗어난 것(24:00, 09:60)은 파서도 거부한다
    return Number(parts[1]) <= 23 && Number(parts[2]) <= 59 ? text : "";
  }
  if (isLegacyHour(text)) {
    const hour = Number(text);
    if (hour >= 0 && hour <= 23) return `${String(hour).padStart(2, "0")}:00`;
  }
  return "";
};

/* 저장할 값. 옛 값은 같은 뜻의 HH:00 으로 표기만 통일한다. */
const newPolicyTime = (value) => {
  const text = String(value || "").trim();
  if (isLegacyHour(text)) return `${String(Number(text)).padStart(2, "0")}:00`;
  return text;
};

export const normalizeScheduleForSave = (startValue, endValue, timeModified) => {
  if (!timeModified) {
    return {
      start: startValue || EMPTY_CONTEXT_VALUE,
      end: endValue || EMPTY_CONTEXT_VALUE
    };
  }
  const normalize = (value) => splitTimeValue(value)
    .map((time) => newPolicyTime(time))
    .join(",") || EMPTY_CONTEXT_VALUE;
  return { start: normalize(startValue), end: normalize(endValue) };
};
