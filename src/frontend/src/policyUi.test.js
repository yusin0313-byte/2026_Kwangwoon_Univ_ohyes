import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";

test("policy form exposes only whole-policy mismatch controls", async () => {
  const source = await readFile(new URL("./App.jsx", import.meta.url), "utf8");
  assert.match(source, /정책 적용 기준/);
  assert.match(source, /조건 중 하나라도 만족하지 않으면 적용/);
  assert.doesNotMatch(source, /ScheduleModeSelector/);
  assert.doesNotMatch(source, /고급 조건 설정/);
  assert.doesNotMatch(source, /선택한 요일·시간대 이외에 적용/);
});

test("policy manager separates features into accessible workspace tabs", async () => {
  const source = await readFile(new URL("./App.jsx", import.meta.url), "utf8");
  assert.match(source, /role="tablist"/);
  assert.match(source, /실시간 문맥/);
  assert.match(source, /정책 설정/);
  assert.match(source, /정책 관리/);
  assert.match(source, /setActiveTab\("policy-form"\)/);
});
