import { parseContextCondition } from "./policyCondition.js";
import { hasScheduleRestriction } from "./policySchedule.js";

export const POLICY_MODE_MATCH = "match";
export const POLICY_MODE_MISMATCH = "mismatch";
const CONTEXT_FIELDS = ["wifi", "bt", "process", "network", "device"];

export function normalizePolicyMode(value) {
  return value === POLICY_MODE_MISMATCH ? POLICY_MODE_MISMATCH : POLICY_MODE_MATCH;
}

export function hasConfiguredPolicyCondition(form) {
  if (hasScheduleRestriction(form.start, form.end, form.weekdays)) return true;
  return CONTEXT_FIELDS.some((field) => {
    const parsed = parseContextCondition(form[field]);
    return parsed.valid && parsed.values.length > 0;
  });
}

export function hasNegatedContextCondition(form) {
  return CONTEXT_FIELDS.some((field) => parseContextCondition(form[field]).negated);
}
