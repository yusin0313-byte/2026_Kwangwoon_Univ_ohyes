import test from "node:test";
import assert from "node:assert/strict";
import {
  consumeAdminTokenFromFragment,
  exchangeInitialAdminTokenOnce,
  resetInitialAdminTokenExchangeForTest
} from "./adminAuthBootstrap.js";

test("fragment token is captured before the browser address is cleaned", () => {
  const calls = [];
  const locationObject = {
    hash: "#admin-token=signed-token",
    pathname: "/policy/",
    search: "?view=all"
  };
  const historyObject = {
    replaceState: (...args) => calls.push(args)
  };

  assert.equal(
    consumeAdminTokenFromFragment(locationObject, historyObject),
    "signed-token"
  );
  assert.deepEqual(calls, [[null, "", "/policy/?view=all"]]);
});

test("StrictMode remounts share one token exchange", async () => {
  resetInitialAdminTokenExchangeForTest();
  let exchanges = 0;
  const exchange = async (token) => {
    exchanges += 1;
    return { authenticated: true, token };
  };

  const firstMount = exchangeInitialAdminTokenOnce("one-time-token", exchange);
  const secondMount = exchangeInitialAdminTokenOnce("one-time-token", exchange);
  const [firstResult, secondResult] = await Promise.all([firstMount, secondMount]);

  assert.equal(exchanges, 1);
  assert.deepEqual(firstResult, { authenticated: true, token: "one-time-token" });
  assert.deepEqual(secondResult, firstResult);
});
