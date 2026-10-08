import test from "node:test";
import assert from "node:assert/strict";

import {
  isRoomToken,
  isValidRoomName,
  joinNetworkRooms,
  replaceRoomToken,
  roomTokenName,
  roomTokenRef,
  splitNetworkRooms
} from "./roomCondition.js";

test("room token name and ref", () => {
  assert.equal(isRoomToken("room:연구실"), true);
  assert.equal(isRoomToken("gw:aa"), false);
  assert.equal(roomTokenName("room:연구실"), "연구실");
  assert.equal(roomTokenName("room:연구실@ab12"), "연구실");
  assert.equal(roomTokenName("room:연구실~보통~001122334401=-50"), "연구실");
  assert.equal(roomTokenName("gw:aa"), "");
  assert.equal(roomTokenRef("room:연구실@ab12"), "ab12");
  assert.equal(roomTokenRef("room:연구실"), "");
});

test("split and join keep rooms apart from other network values", () => {
  assert.deepEqual(splitNetworkRooms("gw:aa,room:연구실,vpn:on"), {
    rooms: ["room:연구실"],
    others: ["gw:aa", "vpn:on"]
  });
  assert.deepEqual(splitNetworkRooms("X"), { rooms: [], others: [] });
  assert.equal(joinNetworkRooms(["gw:aa"], ["room:연구실@ab12"]), "gw:aa,room:연구실@ab12");
  assert.equal(joinNetworkRooms([], []), "X");
  assert.equal(joinNetworkRooms([], ["room:a"]), "room:a");
});

test("registering the same name again replaces the token", () => {
  assert.deepEqual(replaceRoomToken(["room:a", "room:b"], "room:a@new"), ["room:b", "room:a@new"]);
  assert.deepEqual(replaceRoomToken([], "room:a@x"), ["room:a@x"]);
});

test("room name follows the server rule", () => {
  assert.equal(isValidRoomName("연구실"), true);
  assert.equal(isValidRoomName("0123456789012345678901234567890"), true);   // 31바이트
  assert.equal(isValidRoomName("01234567890123456789012345678901"), false); // 32바이트
  assert.equal(isValidRoomName("가나다라마바사아자차"), true);               // 30바이트
  assert.equal(isValidRoomName("가나다라마바사아자차카"), false);            // 33바이트
  for (const bad of ["", "a:b", "a,b", "a|b", "a~b", "a;b", "a=b", "a\tb", "a\nb"]) {
    assert.equal(isValidRoomName(bad), false, bad);
  }
});
