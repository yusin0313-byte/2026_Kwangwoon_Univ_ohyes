// wifi 필드의 K-of-N (min<K> 토큰) — UI 쪽 도우미.
// 판정 규칙은 src/policy_eval.c(wifi_min_k·wifi_matches), src/backend/api_server.py,
// src/external_app.py 와 같다. 규칙을 바꾸면 넷 다 맞춘다.
//
//   "aa:..,bb:.."       토큰 없음(옛 OR)
//   "min3,aa:..,bb:.."  등록 BSSID 중 로컬 관리 MAC 을 빼고, 앞 5바이트가 같은 것은 한 대로 세어
//                       지금 K 대 이상 보이면 조건 충족
import { EMPTY_CONTEXT_VALUE, parseContextCondition, serializeContextCondition } from "./policyCondition.js";

export const WIFI_MIN_K_MAX = 16;          // include/caafs_struct.h 의 WIFI_CONTEXT_NEEDED
const WIFI_DEVICE_KEY_LEN = 14;            // "aa:bb:cc:dd:ee"
const DEFAULT_MIN_K_CAP = 3;               // 기본 K 의 최댓값

// 첫 바이트의 로컬 관리 비트(0x02) — 휴대폰 핫스팟·Wi-Fi Direct 프린터·공기청정기·가상 BSSID.
// 형식이 이상해도 true(세지 않는 쪽이 안전하다).
export function isLocallyAdministered(bssid) {
  const first = parseInt(String(bssid || "").slice(0, 2), 16);
  if (Number.isNaN(first)) return true;
  return (first & 0x02) !== 0;
}

export function wifiDeviceKey(bssid) {
  return String(bssid || "").trim().toLowerCase().slice(0, WIFI_DEVICE_KEY_LEN);
}

// "min3" → 3, min 토큰이 아니면 0, 형식이 틀리면 -1
function parseMinToken(token) {
  const text = String(token || "").trim();
  if (!text.startsWith("min")) return 0;
  const digits = text.slice(3);
  if (!/^\d+$/.test(digits)) return -1;
  const k = Number(digits);
  return k >= 1 && k <= WIFI_MIN_K_MAX ? k : -1;
}

// 저장된 wifi 필드 → { k, bssids, valid }. k 가 0 이면 토큰 없는 옛 형식이다.
export function splitWifiCondition(value) {
  const { values, valid } = parseContextCondition(value);
  if (!valid) return { k: 0, bssids: [], valid: false };
  if (values.length === 0) return { k: 0, bssids: [], valid: true };
  const k = parseMinToken(values[0]);
  const rest = values.slice(1);
  if (k < 0 || rest.some((item) => parseMinToken(item) !== 0)) {
    return { k: 0, bssids: [], valid: false };
  }
  if (k === 0) return { k: 0, bssids: values, valid: true };
  if (rest.length === 0) return { k: 0, bssids: [], valid: false };
  return { k, bssids: rest, valid: true };
}

// 로컬 관리 MAC 을 빼고 기기 키 종류 수 — K 가 가질 수 있는 최댓값
export function physicalApCount(bssids) {
  return new Set(bssids.filter((b) => !isLocallyAdministered(b)).map(wifiDeviceKey)).size;
}

// 물리 AP n 대일 때 기본 K — 여유(n − K)를 1 이상 남긴다.
//   n=1 → 1, n=2 → 2, n=3 → 2, n≥4 → 3
// 2026-09-30 정지 측정(연구실·집 90회)에서 여유 0 이면 판정 뒤집힘 3회, 1 이상이면 0~1회였다.
// n=2 는 여유를 두면 K=1(하나만 맞아도 통과)이 되어 위조 방지가 사라지므로 2 로 둔다(경고로 알린다).
export function defaultMinK(n) {
  if (n <= 2) return Math.max(n, 1);
  return Math.min(n - 1, DEFAULT_MIN_K_CAP);
}

// 여유(n − K)가 0 이면 AP 하나만 흔들려도 판정이 바뀐다 — UI 경고용
export function hasNoMargin(k, n) {
  return n >= 1 && n - k <= 0;
}

// K 를 1 ~ max(n,1) 로 자른다
export function clampMinK(k, n) {
  const upper = Math.max(n, 1);
  const value = Number.isInteger(k) ? k : defaultMinK(n);
  return Math.min(Math.max(value, 1), upper);
}

// (BSSID 목록, K) → 저장할 문자열. 목록이 비면 X
export function serializeWifiCondition(bssids, k) {
  const csv = serializeContextCondition(bssids);
  if (csv === EMPTY_CONTEXT_VALUE) return EMPTY_CONTEXT_VALUE;
  const n = physicalApCount(csv.split(","));
  return `min${clampMinK(k, n)},${csv}`;
}

// 저장 직전 정규화 — 토큰이 없는 옛 값도 기본 K 를 붙여 K-of-N 으로 바꾼다(2026-09-30 결정)
export function normalizeWifiForSave(value) {
  const { k, bssids, valid } = splitWifiCondition(value);
  if (!valid) return value;           // 잘못된 값은 그대로 보내 서버가 400 으로 알려준다
  if (bssids.length === 0) return EMPTY_CONTEXT_VALUE;
  const n = physicalApCount(bssids);
  return serializeWifiCondition(bssids, k > 0 ? k : defaultMinK(n));
}

// 정책 목록 표시용
export function formatWifiCondition(value) {
  const { k, bssids, valid } = splitWifiCondition(value);
  if (!valid) return "잘못된 조건";
  if (bssids.length === 0) return "-";
  return k > 0 ? `AP ${k}대 이상 · ${bssids.join(", ")}` : bssids.join(", ");
}
