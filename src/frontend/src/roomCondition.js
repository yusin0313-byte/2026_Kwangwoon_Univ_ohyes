// 방 조건(room:) — network 칸 안의 room 토큰을 다른 network 값과 나눠 다룬다.
//
// 브라우저가 다루는 room 토큰은 두 가지뿐이다(지문 = BSSID·세기는 서버가 보내지 않는다).
//   room:이름        저장된 방 — 서버가 정책을 저장할 때 같은 이름의 지문으로 바꾼다
//   room:이름@ref    방금 등록한 방 — ref 는 서버 메모리에 있는 지문을 가리킨다
// 서버 쪽 규칙은 src/room_match.py, 계획은 plans/PLAN_wifi_방등록_2026-09-30.md.
import {
  EMPTY_CONTEXT_VALUE,
  parseContextCondition,
  serializeContextCondition
} from "./policyCondition.js";

export const ROOM_PREFIX = "room:";

// 범위 = 방 안/밖 임계(좁게 8/12 · 보통 10/14 · 넓게 12/16, room_match.c 와 같음)
export const ROOM_RANGES = [
  { value: "좁게", label: "좁게 (책상 주변)" },
  { value: "보통", label: "보통 (방 하나)" },
  { value: "넓게", label: "넓게 (큰 방)" }
];
export const DEFAULT_ROOM_RANGE = "보통";

// 이름에 쓸 수 없는 문자 — 정책 구분자(, |)와 토큰 구분자(: ~ ; =), 탭·줄바꿈
const ROOM_NAME_FORBIDDEN = /[,|:~;=\t\r\n]/;
const ROOM_NAME_MAX_BYTES = 31;

export function isRoomToken(value) {
  return String(value || "").trim().startsWith(ROOM_PREFIX);
}

// "room:연구실@ab12" / "room:연구실" / "room:연구실~보통~…" → "연구실"
export function roomTokenName(token) {
  if (!isRoomToken(token)) return "";
  const body = String(token).trim().slice(ROOM_PREFIX.length);
  return body.split(/[@~]/)[0];
}

// 방금 등록해 ref 가 붙은 토큰인지
export function roomTokenRef(token) {
  if (!isRoomToken(token)) return "";
  const body = String(token).trim().slice(ROOM_PREFIX.length);
  const at = body.indexOf("@");
  return at >= 0 ? body.slice(at + 1) : "";
}

// network CSV → { rooms, others }. 잘못된 조건이면 둘 다 빈 배열
export function splitNetworkRooms(value) {
  const { values } = parseContextCondition(value);
  return {
    rooms: values.filter(isRoomToken),
    others: values.filter((item) => !isRoomToken(item))
  };
}

// 다시 하나의 network CSV 로. 둘 다 비면 "X"
export function joinNetworkRooms(others, rooms) {
  const merged = [...(others || []), ...(rooms || [])];
  return merged.length ? serializeContextCondition(merged) : EMPTY_CONTEXT_VALUE;
}

// 같은 이름의 토큰을 빼고 새 토큰을 넣는다(같은 방을 다시 등록하면 새 것으로)
export function replaceRoomToken(rooms, token) {
  const name = roomTokenName(token);
  return [...(rooms || []).filter((item) => roomTokenName(item) !== name), token];
}

// 서버 room_name_is_valid() 와 같은 규칙 — UTF-8 31바이트 이하(한글 약 10자)
export function isValidRoomName(name) {
  const text = String(name || "");
  if (!text || ROOM_NAME_FORBIDDEN.test(text)) return false;
  return new TextEncoder().encode(text).length <= ROOM_NAME_MAX_BYTES;
}
