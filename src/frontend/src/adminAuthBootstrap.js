let initialExchangePromise = null;

export function consumeAdminTokenFromFragment(locationObject, historyObject) {
  const fragment = new URLSearchParams(String(locationObject.hash || "").replace(/^#/, ""));
  const token = fragment.get("admin-token");
  if (token) {
    // 주소 표시줄에서는 즉시 지우되, 모듈이 가진 값은 StrictMode 재마운트 동안 유지한다.
    historyObject.replaceState(
      null,
      "",
      `${locationObject.pathname}${locationObject.search || ""}`
    );
  }
  return token;
}

export function exchangeInitialAdminTokenOnce(token, exchange) {
  if (!token) return Promise.resolve(null);
  // React StrictMode는 개발 중 effect를 재실행한다. 두 mount가 같은 Promise를
  // 기다리게 해 일회용 토큰을 두 번 제출하거나 첫 결과를 잃지 않도록 한다.
  if (!initialExchangePromise) {
    initialExchangePromise = Promise.resolve().then(() => exchange(token));
  }
  return initialExchangePromise;
}

// Node 단위 테스트가 모듈 singleton을 테스트 간 격리할 때만 사용한다.
export function resetInitialAdminTokenExchangeForTest() {
  initialExchangePromise = null;
}
