export const EMPTY_CONTEXT_VALUE = "X";

export function parseContextCondition(value) {
  if (value === undefined || value === null) {
    return { values: [], negated: false, valid: true };
  }
  const text = String(value).trim();
  if (text.toUpperCase() === EMPTY_CONTEXT_VALUE) {
    return { values: [], negated: false, valid: true };
  }

  const negated = text.startsWith("!");
  const values = (negated ? text.slice(1) : text)
    .split(",")
    .map((item) => item.trim());
  const valid = Boolean(text) && values.every((item) => item && !item.includes("!") && item.toUpperCase() !== EMPTY_CONTEXT_VALUE);
  return valid
    ? { values, negated, valid: true }
    : { values: [], negated: false, valid: false };
}

export function serializeContextCondition(values, negated) {
  const normalizedValues = [...new Set(values.map((value) => String(value).trim()).filter(Boolean))];
  if (normalizedValues.length === 0) return EMPTY_CONTEXT_VALUE;
  if (normalizedValues.some((value) => value.includes("!") || value.toUpperCase() === EMPTY_CONTEXT_VALUE)) {
    return EMPTY_CONTEXT_VALUE;
  }
  return `${negated ? "!" : ""}${normalizedValues.join(",")}`;
}

export function formatContextCondition(value) {
  const { values, negated, valid } = parseContextCondition(value);
  if (!valid) return "잘못된 조건";
  if (values.length === 0) return "-";
  const displayValues = values.map((item) => item.replace(/^vpn:/, "VPN "));
  return negated ? `${displayValues.join(", ")} 아님` : displayValues.join(", ");
}
