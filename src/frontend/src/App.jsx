import React, { useCallback, useEffect, useMemo, useRef, useState } from "react";
import {
  Activity,
  Bluetooth,
  Check,
  ChevronUp,
  Cpu,
  Database,
  File,
  FileLock2,
  Folder,
  FolderSearch,
  HardDrive,
  Eye,
  EyeOff,
  Loader2,
  LogOut,
  Network,
  Pencil,
  Plus,
  RefreshCw,
  ShieldCheck,
  Trash2,
  Wifi,
  X
} from "lucide-react";
import {
  EMPTY_CONTEXT_VALUE,
  formatContextCondition,
  parseContextCondition,
  serializeContextCondition
} from "./policyCondition";
import {
  convertLegacyRange,
  isLegacyHour,
  normalizeScheduleForSave,
  normalizeScheduleWeekdays,
  parseScheduleWeekdays,
  pickerTimeParts,
  serializePickerTime,
  splitTimeValue,
  timeInputValue
} from "./policySchedule";
import {
  hasConfiguredPolicyCondition,
  normalizePolicyMode,
  POLICY_MODE_MATCH,
  POLICY_MODE_MISMATCH
} from "./policyMode";
import {
  consumeAdminTokenFromFragment,
  exchangeInitialAdminTokenOnce
} from "./adminAuthBootstrap";

// 127.0.0.1과 localhost를 섞으면 SameSite=Strict 쿠키가 빠질 수 있으므로
// 현재 프론트엔드와 같은 loopback 호스트명을 API에도 사용한다.
const API_HOST = window.location.hostname === "localhost" ? "localhost" : "127.0.0.1";
const API_BASE_URL = `http://${API_HOST}:5000/api`;
const INITIAL_ADMIN_TOKEN = consumeAdminTokenFromFragment(window.location, window.history);
const ACTIONS = ["deny", "read_only", "auto_run", "show"];
const WEEKDAY_LABELS = ["월", "화", "수", "목", "금", "토", "일"];
const PICKER_HOURS = Array.from({ length: 12 }, (_, index) => String(index + 1));
const PICKER_MINUTES = ["00", "30"];

const parentDirectory = (path) => {
  const normalized = String(path || "").replace(/\/+$/, "");
  const separatorIndex = normalized.lastIndexOf("/");
  if (separatorIndex <= 0) return "/";
  return normalized.slice(0, separatorIndex);
};

const createRuleId = (path) => {
  const name = String(path || "").replace(/\/+$/, "").split("/").pop() || "policy";
  const safeName = name.toLowerCase().replace(/[^a-z0-9_-]+/g, "_").replace(/^_+|_+$/g, "") || "policy";
  return `${safeName}_${Date.now().toString(36)}`;
};

const splitContextValue = (value) => {
  if (!value || value === EMPTY_CONTEXT_VALUE) return [];
  return value.split(",").map((item) => item.trim()).filter(Boolean);
};

const formatWeekdays = (value) => {
  const { days, valid } = parseScheduleWeekdays(value);
  if (!valid) return "잘못된 조건";
  const label = days.length ? days.map(Number).map((day) => WEEKDAY_LABELS[day - 1]).join(", ") : "모든 요일";
  return days.length ? label : "제한 없음";
};

const formatFileSize = (size) => {
  if (size === null || size === undefined) return "";
  const units = ["B", "KB", "MB", "GB", "TB"];
  let nextSize = Number(size);
  let unitIndex = 0;
  while (nextSize >= 1024 && unitIndex < units.length - 1) {
    nextSize /= 1024;
    unitIndex += 1;
  }
  return `${nextSize >= 10 || unitIndex === 0 ? nextSize.toFixed(0) : nextSize.toFixed(1)} ${units[unitIndex]}`;
};

const formatModifiedAt = (timestamp) => {
  if (!timestamp) return "";
  return new Date(timestamp * 1000).toLocaleString();
};

function App() {
  const [auth, setAuth] = useState({
    loading: true,
    authenticated: false,
    manager_configured: null,
    expires_at: null,
    error: ""
  });
  const [authNow, setAuthNow] = useState(() => Math.floor(Date.now() / 1000));
  const [loggingOut, setLoggingOut] = useState(false);
  const csrfToken = useRef("");
  const [context, setContext] = useState({
    wifi: [],
    bt: [],
    process: [],
    all_processes: [],
    visible_processes: [],
    hidden_processes: [],
    connected_wifi: null,
    connected_bt: [],
    gateway: null,
    devices: []
  });
  const [policies, setPolicies] = useState([]);
  const [scanRootPolicy, setScanRootPolicy] = useState(null);
  const [scanPath, setScanPath] = useState("");
  const [showHiddenProcesses, setShowHiddenProcesses] = useState(false);
  const [activeTab, setActiveTab] = useState("context");
  const [loading, setLoading] = useState({ context: false, policies: false, submit: false, delete: "" });
  const [notice, setNotice] = useState(null);
  const policyFetchSequence = useRef(0);
  const [policyForm, setPolicyForm] = useState({
    target_file: "",
    rule_id: "",
    start: "",
    end: "",
    time_modified: false,
    weekdays: EMPTY_CONTEXT_VALUE,
    wifi: EMPTY_CONTEXT_VALUE,
    bt: EMPTY_CONTEXT_VALUE,
    process: EMPTY_CONTEXT_VALUE,
    network: EMPTY_CONTEXT_VALUE,
    device: EMPTY_CONTEXT_VALUE,
    mode: POLICY_MODE_MATCH,
    action: "deny",
    hide: false,
    auto_close: false
  });

  const showNotice = useCallback((type, message) => {
    setNotice({ type, message });
    window.clearTimeout(showNotice.timeoutId);
    showNotice.timeoutId = window.setTimeout(() => setNotice(null), 5200);
  }, []);

  const lockManager = useCallback((error = "") => {
    csrfToken.current = "";
    setPolicies([]);
    setScanRootPolicy(null);
    setAuth((current) => ({
      loading: false,
      authenticated: false,
      manager_configured: current.manager_configured,
      expires_at: null,
      error
    }));
  }, []);

  const applyAuthenticatedStatus = useCallback((data) => {
    csrfToken.current = data.csrf_token || csrfToken.current;
    setAuth({
      loading: false,
      authenticated: true,
      manager_configured: Boolean(data.manager_configured),
      expires_at: data.expires_at || null,
      error: ""
    });
  }, []);

  const fetchAuthStatus = useCallback(async () => {
    const response = await fetch(`${API_BASE_URL}/auth/status`, {
      cache: "no-store",
      credentials: "include"
    });
    const data = await response.json().catch(() => ({}));
    if (!response.ok) throw new Error(data.message || "인증 상태를 확인하지 못했습니다.");
    return data;
  }, []);

  const requestJson = useCallback(async (path, options = {}) => {
    const method = String(options.method || "GET").toUpperCase();
    const csrfHeaders = ["POST", "DELETE", "PATCH", "PUT"].includes(method) && csrfToken.current
      ? { "X-CSRF-Token": csrfToken.current }
      : {};
    const response = await fetch(`${API_BASE_URL}${path}`, {
      cache: "no-store",
      credentials: "include",
      ...options,
      // options.headers가 공통 CSRF 헤더를 덮어쓰지 않게 마지막에 합친다.
      headers: { "Content-Type": "application/json", ...csrfHeaders, ...(options.headers || {}) }
    });
    const data = await response.json().catch(() => ({}));
    if (!response.ok) {
      if (response.status === 401) {
        lockManager("관리자 세션이 만료되었거나 폐기되었습니다. 다시 승인을 받으세요.");
      }
      throw new Error(data.message || data.error || `API request failed: ${response.status}`);
    }
    return data;
  }, [lockManager]);

  const fetchContext = useCallback(async () => {
    setLoading((prev) => ({ ...prev, context: true }));
    try {
      const data = await requestJson("/context");
      setContext({
        wifi: data.wifi || [],
        bt: data.bt || [],
        process: data.process || [],
        all_processes: data.all_processes || data.process || [],
        visible_processes: data.visible_processes || data.process || [],
        hidden_processes: data.hidden_processes || [],
        connected_wifi: data.connected_wifi || null,
        connected_bt: data.connected_bt || [],
        gateway: data.gateway || null,
        devices: data.devices || []
      });
    } catch (error) {
      showNotice("error", `문맥 정보를 불러오지 못했습니다. Flask 서버와 CAAFS 데몬을 확인하세요. (${error.message})`);
    } finally {
      setLoading((prev) => ({ ...prev, context: false }));
    }
  }, [requestJson, showNotice]);

  const fetchPolicies = useCallback(async (pathOverride) => {
    const requestedPath = typeof pathOverride === "string" ? pathOverride.trim() : scanPath.trim();
    if (!requestedPath) {
      showNotice("error", "조회할 폴더 경로를 입력하세요.");
      return;
    }

    const requestSequence = ++policyFetchSequence.current;
    setLoading((prev) => ({ ...prev, policies: true }));
    try {
      const data = await requestJson(
        `/policies?path=${encodeURIComponent(requestedPath)}&_=${Date.now()}`
      );
      if (requestSequence !== policyFetchSequence.current) return;
      const result = Array.isArray(data) ? data : data.policies || [];
      setPolicies(result);
      setScanRootPolicy(Array.isArray(data) ? null : data.scan_root_effective_policy || null);
      showNotice("success", `${result.length}개의 정책을 불러왔습니다.`);
    } catch (error) {
      if (requestSequence !== policyFetchSequence.current) return;
      setPolicies([]);
      setScanRootPolicy(null);
      showNotice("error", `정책 목록을 불러오지 못했습니다. (${error.message})`);
    } finally {
      if (requestSequence === policyFetchSequence.current) {
        setLoading((prev) => ({ ...prev, policies: false }));
      }
    }
  }, [requestJson, scanPath, showNotice]);

  const selectPolicyTarget = useCallback((file) => {
    const targetFile = String(file?.absolute_path || "").trim();
    if (!targetFile) return;

    const suggestedRoot = file?.type === "directory" ? targetFile : parentDirectory(targetFile);
    // 대상을 고르면 아래 정책 목록이 보는 폴더도 같이 옮긴다.
    // 예전에는 scanPath 가 비어 있을 때만 채워서, 한 번 다른 폴더를 스캔해두면
    // 그 값이 계속 남았다 -> 저장이 400 으로 막혔다.
    setScanPath(suggestedRoot);
    setPolicyForm((current) => ({
      ...current,
      target_file: targetFile,
      rule_id: current.rule_id.trim() || createRuleId(targetFile)
    }));
  }, []);

  const submitPolicy = async (event) => {
    event.preventDefault();
    const targetFile = policyForm.target_file.trim();
    if (!targetFile) {
      showNotice("error", "정책을 적용할 파일 또는 폴더를 먼저 선택하세요.");
      return;
    }

    const ruleId = policyForm.rule_id.trim() || createRuleId(targetFile);
    // 정책 저장 범위(policy_root)는 '지금 보고 있는 폴더'가 아니라 '대상이 있는 폴더'다.
    // scanPath 를 쓰면 다른 폴더를 보는 중일 때 서버가 400 target_outside_policy_root 로 거부한다
    // (api_server.py:538). 대상이 폴더여도 부모를 주면 검사를 통과한다.
    const policyRoot = parentDirectory(targetFile);
    const normalizedSchedule = normalizeScheduleForSave(
      policyForm.start, policyForm.end, policyForm.time_modified
    );
    const normalizedForm = { ...policyForm, ...normalizedSchedule };
    if (normalizePolicyMode(policyForm.mode) === POLICY_MODE_MISMATCH &&
        !hasConfiguredPolicyCondition(normalizedForm)) {
      showNotice("error", "‘조건 중 하나라도 만족하지 않으면 적용’은 시간·요일 또는 문맥 조건을 하나 이상 설정해야 합니다.");
      return;
    }
    const payload = {
      ...normalizedForm,
      mode: normalizePolicyMode(policyForm.mode),
      target_file: targetFile,
      rule_id: ruleId,
      policy_root: policyRoot
    };

    setPolicyForm((current) => ({
      ...current, rule_id: ruleId, ...normalizedSchedule, time_modified: false
    }));
    setScanPath(policyRoot);

    setLoading((prev) => ({ ...prev, submit: true }));
    try {
      await requestJson("/policy", {
        method: "POST",
        body: JSON.stringify(payload)
      });
      showNotice("success", "정책이 성공적으로 주입/수정되었습니다.");
      await fetchPolicies(policyRoot);
    } catch (error) {
      showNotice("error", `정책 저장 실패: ${error.message}`);
    } finally {
      setLoading((prev) => ({ ...prev, submit: false }));
    }
  };

  const editPolicy = (policy) => {
    setPolicyForm({
      target_file: policy.target_file || "",
      rule_id: policy.rule_id || "",
      start: policy.start || EMPTY_CONTEXT_VALUE,
      end: policy.end || EMPTY_CONTEXT_VALUE,
      time_modified: false,
      weekdays: policy.weekdays || EMPTY_CONTEXT_VALUE,
      wifi: policy.wifi || EMPTY_CONTEXT_VALUE,
      bt: policy.bt || EMPTY_CONTEXT_VALUE,
      process: policy.process || EMPTY_CONTEXT_VALUE,
      network: policy.network || EMPTY_CONTEXT_VALUE,
      device: policy.device || EMPTY_CONTEXT_VALUE,
      mode: normalizePolicyMode(policy.mode),
      action: policy.action || "deny",
      hide: Boolean(policy.hide),
      auto_close: Boolean(policy.auto_close)
    });
    setActiveTab("policy-form");
    showNotice("success", "선택한 정책을 수정 폼에 불러왔습니다.");
  };

  const createPolicyForTarget = (target) => {
    const targetFile = String(target?.target_file || "").trim();
    if (!targetFile) return;
    setPolicyForm({
      target_file: targetFile,
      rule_id: createRuleId(targetFile),
      start: EMPTY_CONTEXT_VALUE,
      end: EMPTY_CONTEXT_VALUE,
      time_modified: false,
      weekdays: EMPTY_CONTEXT_VALUE,
      wifi: EMPTY_CONTEXT_VALUE,
      bt: EMPTY_CONTEXT_VALUE,
      process: EMPTY_CONTEXT_VALUE,
      network: EMPTY_CONTEXT_VALUE,
      device: EMPTY_CONTEXT_VALUE,
      mode: POLICY_MODE_MATCH,
      action: "deny",
      hide: false,
      auto_close: false
    });
    setActiveTab("policy-form");
    showNotice("success", "정책이 없는 항목을 새 정책 대상으로 선택했습니다.");
  };

  const deletePolicy = async (targetFile, ruleId) => {
    if (!targetFile) {
      showNotice("error", "삭제할 대상 파일 경로가 없습니다.");
      return;
    }

    const deleteKey = `${targetFile}:${ruleId || ""}`;
    setLoading((prev) => ({ ...prev, delete: deleteKey }));
    try {
      await requestJson("/policy", {
        method: "DELETE",
        body: JSON.stringify({ target_file: targetFile, rule_id: ruleId })
      });
      showNotice("success", "정책이 삭제되었습니다.");
      await fetchPolicies();
    } catch (error) {
      showNotice("error", `정책 삭제 실패: ${error.message}`);
    } finally {
      setLoading((prev) => ({ ...prev, delete: "" }));
    }
  };

  const logout = useCallback(async () => {
    setLoggingOut(true);
    try {
      await requestJson("/auth/logout", { method: "POST", body: "{}" });
      lockManager();
    } catch (error) {
      lockManager(`로그아웃 처리 중 오류가 발생했습니다. (${error.message})`);
    } finally {
      setLoggingOut(false);
    }
  }, [lockManager, requestJson]);

  useEffect(() => {
    let active = true;

    const initializeAuthentication = async () => {
      const adminToken = INITIAL_ADMIN_TOKEN;

      try {
        const status = await fetchAuthStatus();
        if (!active) return;
        if (status.authenticated) {
          applyAuthenticatedStatus(status);
          return;
        }

        if (!adminToken) {
          csrfToken.current = "";
          setAuth({
            loading: false,
            authenticated: false,
            manager_configured: Boolean(status.manager_configured),
            expires_at: null,
            error: ""
          });
          return;
        }

        const exchangeData = await exchangeInitialAdminTokenOnce(adminToken, async (token) => {
          const exchangeResponse = await fetch(`${API_BASE_URL}/auth/exchange`, {
            method: "POST",
            cache: "no-store",
            credentials: "include",
            headers: { "Content-Type": "application/json" },
            body: JSON.stringify({ token })
          });
          const data = await exchangeResponse.json().catch(() => ({}));
          if (!exchangeResponse.ok) {
            throw new Error(data.message || "관리자 승인 토큰을 교환하지 못했습니다.");
          }
          return data;
        });
        if (!active) return;
        applyAuthenticatedStatus({ ...exchangeData, manager_configured: true });
      } catch (error) {
        if (!active) return;
        csrfToken.current = "";
        setAuth((current) => ({
          loading: false,
          authenticated: false,
          manager_configured: current.manager_configured,
          expires_at: null,
          error: `${error.message} 관리자 승인 명령을 다시 실행하세요.`
        }));
      }
    };

    initializeAuthentication();
    return () => { active = false; };
  }, [applyAuthenticatedStatus, fetchAuthStatus]);

  useEffect(() => {
    if (!auth.authenticated) return undefined;
    const intervalId = window.setInterval(async () => {
      setAuthNow(Math.floor(Date.now() / 1000));
      try {
        const status = await fetchAuthStatus();
        if (status.authenticated) {
          applyAuthenticatedStatus(status);
        } else {
          lockManager("관리자 세션이 만료되었거나 폐기되었습니다. 다시 승인을 받으세요.");
        }
      } catch (error) {
        lockManager(`인증 상태를 확인하지 못했습니다. (${error.message})`);
      }
    }, 30000);
    return () => window.clearInterval(intervalId);
  }, [applyAuthenticatedStatus, auth.authenticated, fetchAuthStatus, lockManager]);

  useEffect(() => {
    if (!auth.authenticated) return undefined;
    fetchContext();
    const intervalId = window.setInterval(fetchContext, 10000);
    return () => window.clearInterval(intervalId);
  }, [auth.authenticated, fetchContext]);

  if (auth.loading) {
    return <AuthenticationLoadingScreen />;
  }

  if (!auth.authenticated) {
    return (
      <AuthenticationRequiredScreen
        managerConfigured={auth.manager_configured}
        error={auth.error}
      />
    );
  }

  return (
    <main className="min-h-screen bg-caafs-ink text-slate-100">
      <div className="pointer-events-none fixed inset-0 bg-[radial-gradient(circle_at_top_right,rgba(56,189,248,0.16),transparent_32%),linear-gradient(180deg,rgba(15,23,42,0),rgba(7,17,31,0.92))]" />
      <div className="relative mx-auto flex w-full max-w-[1680px] flex-col gap-6 px-4 py-5 sm:px-6 lg:px-8 xl:px-10">
        <Header
          onRefresh={fetchContext}
          refreshing={loading.context}
          expiresAt={auth.expires_at}
          now={authNow}
          onLogout={logout}
          loggingOut={loggingOut}
        />
        {notice && <Notice type={notice.type} message={notice.message} />}

        <WorkspaceTabs activeTab={activeTab} onChange={setActiveTab} />

        <div
          id="tab-panel-context"
          role="tabpanel"
          aria-labelledby="tab-context"
          hidden={activeTab !== "context"}
          className="min-h-[32rem] space-y-6"
        >
          <SystemOverview context={context} policyCount={policies.length} />
          <ContextDashboard
            context={context}
            loading={loading.context}
            showHiddenProcesses={showHiddenProcesses}
            onToggleHiddenProcesses={() => setShowHiddenProcesses((prev) => !prev)}
          />
        </div>

        <div
          id="tab-panel-policy-form"
          role="tabpanel"
          aria-labelledby="tab-policy-form"
          hidden={activeTab !== "policy-form"}
          className="min-h-[32rem]"
        >
          <div className="mx-auto max-w-5xl">
            <PolicyForm
              context={context}
              form={policyForm}
              policyRoot={scanPath}
              loading={loading.submit}
              showHiddenProcesses={showHiddenProcesses}
              onToggleHiddenProcesses={() => setShowHiddenProcesses((prev) => !prev)}
              onChange={setPolicyForm}
              onTargetSelect={selectPolicyTarget}
              onSubmit={submitPolicy}
            />
          </div>
        </div>

        <div
          id="tab-panel-policy-list"
          role="tabpanel"
          aria-labelledby="tab-policy-list"
          hidden={activeTab !== "policy-list"}
          className="min-h-[32rem]"
        >
          <PolicyTable
            policies={policies}
            scanRootPolicy={scanRootPolicy}
            scanPath={scanPath}
            loading={loading}
            onScanPathChange={setScanPath}
            onScan={fetchPolicies}
            onCreate={createPolicyForTarget}
            onEdit={editPolicy}
            onDelete={deletePolicy}
          />
        </div>
      </div>
    </main>
  );
}

function AuthenticationLoadingScreen() {
  return (
    <main className="flex min-h-screen items-center justify-center bg-caafs-ink px-4 text-slate-100">
      <div className="flex items-center gap-3 rounded-2xl border border-slate-700 bg-caafs-panel px-6 py-5 shadow-2xl">
        <Loader2 className="h-6 w-6 animate-spin text-sky-300" />
        <span className="font-semibold">관리자 승인 상태를 확인하고 있습니다.</span>
      </div>
    </main>
  );
}

function AuthenticationRequiredScreen({ managerConfigured, error }) {
  return (
    <main className="flex min-h-screen items-center justify-center bg-caafs-ink px-4 text-slate-100">
      <section className="w-full max-w-2xl rounded-2xl border border-slate-700 bg-caafs-panel/95 p-7 shadow-2xl shadow-slate-950/50 sm:p-10">
        <div className="flex items-center gap-3 text-amber-300">
          <ShieldCheck className="h-8 w-8" />
          <span className="text-sm font-semibold uppercase tracking-[0.24em]">CAAFS Policy Manager</span>
        </div>
        <h1 className="mt-5 text-3xl font-bold text-white">관리자 승인이 필요합니다</h1>
        <p className="mt-3 leading-7 text-slate-300">
          일반 사용자는 CAAFS 파일시스템을 사용할 수 있지만 정책 설정기에는 접근할 수 없습니다.
          운영체제 관리자가 발급한 5분 유효 일회용 링크로 다시 접속하세요.
        </p>
        {managerConfigured === false ? (
          <div className="mt-6 rounded-xl border border-amber-400/40 bg-amber-400/10 p-4 text-amber-100">
            <p className="font-semibold">정책 설정기 키가 아직 설치되지 않았습니다.</p>
            <code className="mt-2 block rounded bg-slate-950/70 px-3 py-2 text-sm">sudo ./policy-manager/caafs-policy-manager setup</code>
          </div>
        ) : (
          <div className="mt-6 rounded-xl border border-sky-400/30 bg-sky-400/10 p-4 text-sky-100">
            <p className="font-semibold">관리자에게 다음 명령 실행을 요청하세요.</p>
            <code className="mt-2 block rounded bg-slate-950/70 px-3 py-2 text-sm">sudo ./policy-manager/caafs-policy-manager open</code>
          </div>
        )}
        {error && <div className="mt-5 rounded-lg border border-red-400/40 bg-red-500/10 px-4 py-3 text-sm text-red-100">{error}</div>}
      </section>
    </main>
  );
}

function Header({ onRefresh, refreshing, expiresAt, now, onLogout, loggingOut }) {
  const remainingSeconds = Math.max(0, Number(expiresAt || 0) - Number(now || 0));
  const remainingMinutes = Math.ceil(remainingSeconds / 60);
  return (
    <header className="flex flex-col gap-4 rounded-2xl border border-slate-700/70 bg-caafs-panel/95 px-5 py-5 shadow-xl shadow-slate-950/20 sm:px-7 lg:flex-row lg:items-center lg:justify-between">
      <div>
        <div className="flex items-center gap-3 text-caafs-cyan">
          <ShieldCheck className="h-7 w-7" />
          <span className="text-sm font-semibold uppercase tracking-[0.28em]">CAAFS Control Plane</span>
        </div>
        <h1 className="mt-2 text-2xl font-bold tracking-tight text-white sm:text-3xl">CAAFS Policy Manager</h1>
      </div>
      <div className="flex flex-col gap-2 sm:flex-row sm:items-center">
        <div className="rounded-lg border border-emerald-400/30 bg-emerald-400/10 px-3 py-2 text-sm text-emerald-100">
          관리자 세션 · 약 {remainingMinutes}분 남음
        </div>
        <button
          onClick={onRefresh}
          className="inline-flex items-center justify-center gap-2 rounded-lg border border-sky-400/50 bg-sky-400/10 px-4 py-2.5 text-sm font-semibold text-sky-100 shadow-lg shadow-sky-950/20 transition hover:bg-sky-400/20"
        >
          <RefreshCw className={`h-4 w-4 ${refreshing ? "animate-spin" : ""}`} />
          문맥 새로고침
        </button>
        <button
          onClick={onLogout}
          disabled={loggingOut}
          className="inline-flex items-center justify-center gap-2 rounded-lg border border-slate-600 bg-slate-800 px-4 py-2.5 text-sm font-semibold text-slate-100 transition hover:bg-slate-700 disabled:opacity-60"
        >
          <LogOut className="h-4 w-4" />
          로그아웃
        </button>
      </div>
    </header>
  );
}

function WorkspaceTabs({ activeTab, onChange }) {
  const tabs = [
    {
      id: "context",
      icon: Activity,
      label: "실시간 문맥",
      description: "현재 시스템 상태 확인"
    },
    {
      id: "policy-form",
      icon: FileLock2,
      label: "정책 설정",
      description: "새 정책 생성 및 수정"
    },
    {
      id: "policy-list",
      icon: Database,
      label: "정책 관리",
      description: "저장된 정책 조회 및 관리"
    }
  ];

  const moveFocus = (event, index) => {
    if (!["ArrowLeft", "ArrowRight", "Home", "End"].includes(event.key)) return;
    event.preventDefault();
    let nextIndex = index;
    if (event.key === "ArrowLeft") nextIndex = (index - 1 + tabs.length) % tabs.length;
    if (event.key === "ArrowRight") nextIndex = (index + 1) % tabs.length;
    if (event.key === "Home") nextIndex = 0;
    if (event.key === "End") nextIndex = tabs.length - 1;
    onChange(tabs[nextIndex].id);
    event.currentTarget.parentElement?.children[nextIndex]?.focus();
  };

  return (
    <nav
      aria-label="정책 설정기 메뉴"
      className="rounded-2xl border border-caafs-line bg-caafs-panel/90 p-2 shadow-xl shadow-slate-950/20"
    >
      <div role="tablist" aria-label="기능별 화면" className="grid gap-2 sm:grid-cols-3">
        {tabs.map(({ id, icon: Icon, label, description }, index) => {
          const selected = activeTab === id;
          return (
            <button
              key={id}
              id={`tab-${id}`}
              type="button"
              role="tab"
              aria-selected={selected}
              aria-controls={`tab-panel-${id}`}
              tabIndex={selected ? 0 : -1}
              onClick={() => onChange(id)}
              onKeyDown={(event) => moveFocus(event, index)}
              className={`flex min-w-0 items-center gap-3 rounded-xl border px-4 py-3 text-left transition focus:outline-none focus-visible:ring-2 focus-visible:ring-sky-300 ${
                selected
                  ? "border-sky-400/50 bg-sky-400/15 text-white shadow-lg shadow-sky-950/20"
                  : "border-transparent text-slate-400 hover:border-slate-700 hover:bg-slate-800/70 hover:text-slate-100"
              }`}
            >
              <span className={`flex h-10 w-10 shrink-0 items-center justify-center rounded-lg ${selected ? "bg-sky-400 text-slate-950" : "bg-slate-800 text-slate-300"}`}>
                <Icon className="h-5 w-5" />
              </span>
              <span className="min-w-0">
                <span className="block truncate text-sm font-bold sm:text-base">{label}</span>
                <span className={`mt-0.5 block truncate text-xs ${selected ? "text-sky-100/75" : "text-slate-500"}`}>
                  {description}
                </span>
              </span>
            </button>
          );
        })}
      </div>
    </nav>
  );
}

function SystemOverview({ context, policyCount }) {
  const summaries = [
    { icon: Wifi, label: "Wi-Fi", value: (context.wifi || []).length, detail: "감지된 네트워크" },
    { icon: Bluetooth, label: "Bluetooth", value: (context.bt || []).length, detail: "주변 장치" },
    { icon: HardDrive, label: "Devices", value: (context.devices || []).length, detail: "연결 장치" },
    { icon: Cpu, label: "Processes", value: (context.visible_processes || context.process || []).length, detail: "실행 중" },
    { icon: FileLock2, label: "Policies", value: policyCount, detail: "조회된 정책" }
  ];

  return (
    <section className="grid gap-3 sm:grid-cols-2 lg:grid-cols-5">
      {summaries.map(({ icon: Icon, label, value, detail }) => (
        <div key={label} className="flex items-center gap-4 rounded-xl border border-slate-700/70 bg-caafs-panel/80 px-4 py-3.5 shadow-lg shadow-slate-950/10">
          <div className="flex h-11 w-11 shrink-0 items-center justify-center rounded-xl bg-sky-400/10 text-sky-200 ring-1 ring-inset ring-sky-400/25">
            <Icon className="h-5 w-5" />
          </div>
          <div className="min-w-0">
            <div className="flex items-baseline gap-2">
              <span className="text-xl font-bold text-white">{value}</span>
              <span className="truncate text-sm font-semibold text-slate-200">{label}</span>
            </div>
            <p className="truncate text-xs text-slate-500">{detail}</p>
          </div>
        </div>
      ))}
    </section>
  );
}

function Notice({ type, message }) {
  const styles = type === "success"
    ? "border-emerald-400/40 bg-emerald-400/10 text-emerald-100"
    : "border-red-400/40 bg-red-500/10 text-red-100";

  return (
    <div className={`rounded-lg border px-4 py-3 text-sm shadow-lg ${styles}`}>
      {message}
    </div>
  );
}

function ContextDashboard({ context, loading, showHiddenProcesses, onToggleHiddenProcesses }) {
  const wifiList = context.wifi || [];
  const btList = context.bt || [];
  const connectedWifi = context.connected_wifi || null;
  // 연결된 것들은 카드로 따로 뺀다 — 정책 조건도 connected_wifi: / connected_bt: 로 나뉜다.
  const connectedWifiList = connectedWifi ? [connectedWifi] : [];
  const connectedBtList = context.connected_bt || [];
  const gatewayList = context.gateway ? [context.gateway] : [];
  const deviceList = context.devices || [];
  const visibleProcesses = context.visible_processes || context.process || [];
  const hiddenProcesses = context.hidden_processes || [];
  const processList = showHiddenProcesses
    ? [...visibleProcesses, ...hiddenProcesses]
    : visibleProcesses;

  return (
    <section className="rounded-2xl border border-caafs-line bg-caafs-panel/90 p-5 shadow-2xl shadow-slate-950/30 sm:p-6">
      <SectionTitle icon={Activity} title="실시간 문맥 대시보드" subtitle="10초 간격 자동 갱신" loading={loading} />
      <div className="mt-5 grid items-stretch gap-4 md:grid-cols-2">
        <ContextList
          icon={Wifi}
          title="주변 Wi-Fi"
          emptyText="감지된 Wi-Fi가 없습니다."
          items={wifiList}
          renderItem={(item) => (
            <>
              <p className="font-semibold text-white">{item.ssid || "Unknown SSID"}</p>
              <p className="mt-1 text-xs text-slate-400">{item.bssid}</p>
              <p className="mt-2 text-sm text-sky-200">Signal {item.signal}</p>
            </>
          )}
        />
        <ContextList
          icon={Bluetooth}
          title="주변 Bluetooth"
          emptyText="감지된 Bluetooth 장치가 없습니다."
          items={btList}
          renderItem={(item) => (
            <>
              <p className="font-semibold text-white">{item.name || item.mac}</p>
              {item.name && <p className="mt-1 text-xs text-slate-400">{item.mac}</p>}
              <p className="mt-2 text-sm text-sky-200">RSSI {item.rssi}</p>
              <p className="mt-1 text-xs text-slate-400">Last seen {item.last_seen}</p>
            </>
          )}
        />
        <ContextList
          icon={Network}
          title="Network"
          emptyText="감지된 망 정보가 없습니다."
          items={gatewayList}
          renderItem={(item) => (
            <>
              <p className="font-semibold text-white">Gateway</p>
              <p className="mt-2 text-sm text-sky-200">Gateway MAC {item.gw_mac || "none"}</p>
              <p className="mt-1 text-xs text-slate-400">Subnet {item.subnet || "none"}</p>
              <p className="mt-1 text-xs text-slate-400">VPN {item.tun0 ? "on" : "off"}</p>
            </>
          )}
        />
        <ContextList
          icon={Wifi}
          title="연결된 Wi-Fi"
          emptyText="연결된 Wi-Fi가 없습니다."
          items={connectedWifiList}
          renderItem={(item) => (
            <>
              <p className="font-semibold text-white">{item.ssid || "Unknown SSID"}</p>
              <p className="mt-1 text-xs text-slate-400">{item.bssid}</p>
              <p className="mt-2 text-sm text-sky-200">Signal {item.signal}</p>
            </>
          )}
        />
        <ContextList
          icon={Bluetooth}
          title="연결된 Bluetooth"
          emptyText="연결된 Bluetooth 장치가 없습니다."
          items={connectedBtList}
          renderItem={(item) => (
            <>
              <p className="font-semibold text-white">{item.name || item.mac}</p>
              {item.name && <p className="mt-1 text-xs text-slate-400">{item.mac}</p>}
              <p className="mt-2 text-sm text-sky-200">RSSI {item.rssi}</p>
            </>
          )}
        />
        <ContextList
          icon={HardDrive}
          title="Devices"
          emptyText="감지된 장치가 없습니다."
          items={deviceList}
          renderItem={(item) => (
            <>
              <p className="font-semibold text-white">{item.name || item.model || "Unknown Device"}</p>
              <p className="mt-1 text-xs text-slate-400">{item.subsystem || "unknown"}</p>
              <p className="mt-2 text-sm text-sky-200">{item.model || "No model"}</p>
              <p className="mt-1 break-all text-xs text-slate-400">Serial {item.serial || "none"}</p>
              {item.connected_at ? <p className="mt-1 text-xs text-slate-400">Connected {formatModifiedAt(item.connected_at)}</p> : null}
            </>
          )}
        />
        <ContextList
          icon={Cpu}
          title="Process"
          emptyText="감지된 실행 프로그램이 없습니다."
          items={processList}
          className="md:col-span-2"
          action={(
            <button
              type="button"
              onClick={onToggleHiddenProcesses}
              className="inline-flex items-center gap-1 rounded-md border border-sky-400/40 px-2 py-1 text-xs font-semibold text-sky-100 transition hover:bg-sky-400/10"
            >
              {showHiddenProcesses ? <EyeOff className="h-3.5 w-3.5" /> : <Eye className="h-3.5 w-3.5" />}
              {showHiddenProcesses ? "기본 목록" : `더보기 ${hiddenProcesses.length}`}
            </button>
          )}
          renderItem={(item) => (
            <>
              <p className="font-semibold text-white">{item.name || "Unknown Process"}</p>
              <p className="mt-1 break-all text-xs text-slate-400">{item.path}</p>
              <p className="mt-2 text-sm text-sky-200">
                PID {item.pid}
                {item.process_count > 1 ? ` 외 ${item.process_count - 1}개` : ""}
              </p>
              {item.classification === "hidden" && (
                <p className="mt-1 text-xs text-amber-200">{item.classification_reason}</p>
              )}
            </>
          )}
        />
      </div>
    </section>
  );
}

function ContextList({ icon: Icon, title, items, emptyText, renderItem, action, className = "" }) {
  return (
    <div className={`flex h-full min-h-52 flex-col rounded-xl border border-slate-700/70 bg-caafs-panel2/70 p-4 shadow-inner shadow-slate-950/10 ${className}`}>
      <div className="flex items-center gap-2 text-sky-200">
        <Icon className="h-5 w-5" />
        <h2 className="font-semibold">{title}</h2>
        {action}
        <span className="ml-auto rounded-full bg-sky-400/10 px-2 py-0.5 text-xs text-sky-100">{items.length}</span>
      </div>
      <div className="mt-4 max-h-64 min-h-0 flex-1 space-y-3 overflow-y-auto pr-1">
        {items.length === 0 ? (
          <p className="rounded-lg border border-dashed border-slate-700 px-3 py-5 text-center text-sm text-slate-400">{emptyText}</p>
        ) : (
          items.map((item, index) => (
            <div key={`${title}-${index}`} className="rounded-lg border border-slate-700/80 bg-slate-950/35 p-3 transition hover:border-sky-400/30 hover:bg-slate-900/60">
              {renderItem(item)}
            </div>
          ))
        )}
      </div>
    </div>
  );
}

function PolicyForm({ context, form, policyRoot, loading, showHiddenProcesses, onToggleHiddenProcesses, onChange, onTargetSelect, onSubmit }) {
  const [isFileBrowserOpen, setIsFileBrowserOpen] = useState(false);
  const [targetKind, setTargetKind] = useState("file");
  const wifiOptions = useMemo(() => context.wifi || [], [context.wifi]);
  const btOptions = useMemo(() => context.bt || [], [context.bt]);
  const networkOptions = useMemo(() => {
    const gateway = context.gateway || {};
    const connectedWifi = context.connected_wifi || null;
    const options = [];

    if (gateway.gw_mac) {
      options.push({ key: "gateway-mac", value: `gw:${gateway.gw_mac}`, label: `Gateway MAC / ${gateway.gw_mac}` });
    }
    if (gateway.subnet) {
      options.push({ key: "gateway-subnet", value: `subnet:${gateway.subnet}`, label: `Subnet / ${gateway.subnet}` });
    }
    if (gateway.gw_mac || gateway.subnet || gateway.tun0 !== undefined) {
      options.push({ key: "gateway-vpn", value: `vpn:${gateway.tun0 ? "on" : "off"}`, label: `VPN / ${gateway.tun0 ? "on" : "off"}` });
    }
    if (connectedWifi?.bssid) {
      options.push({
        key: "connected-wifi",
        value: `connected_wifi:${connectedWifi.bssid}`,
        label: `Connected Wi-Fi / ${connectedWifi.ssid || "Unknown SSID"} (${connectedWifi.bssid})`
      });
    }

    // 연결된 BT 는 이름으로 보여주고 값은 MAC 으로 저장한다 (이름은 바뀔 수 있다)
    (context.connected_bt || []).forEach((item, index) => {
      if (!item.mac) return;
      options.push({
        key: `connected-bt-${item.mac}-${index}`,
        value: `connected_bt:${item.mac}`,
        label: `Connected BT / ${item.name ? `${item.name} (${item.mac})` : item.mac}`
      });
    });

    return options;
  }, [context.gateway, context.connected_wifi, context.connected_bt]);
  const deviceOptions = useMemo(() => (
    (context.devices || []).map((item, index) => ({
      key: `${item.subsystem}-${item.model}-${item.serial}-${item.name}-${index}`,
      value: `device:${item.subsystem || "unknown"}:${item.model || "NULL"}:${item.serial || "NULL"}:${item.name || "unknown"}`,
      label: `${item.name || item.model || "Unknown Device"} / ${item.subsystem || "unknown"} / ${item.model || "NULL"} / ${item.serial || "NULL"}`
    }))
  ), [context.devices]);
  const processOptions = useMemo(() => {
    const visibleProcesses = context.visible_processes || context.process || [];
    const hiddenProcesses = context.hidden_processes || [];
    return showHiddenProcesses
      ? [...visibleProcesses, ...hiddenProcesses]
      : visibleProcesses;
  }, [context.visible_processes, context.hidden_processes, context.process, showHiddenProcesses]);

  const update = (field, value) => onChange((prev) => ({ ...prev, [field]: value }));

  return (
    <section className="rounded-2xl border border-caafs-line bg-caafs-panel/95 p-5 shadow-2xl shadow-slate-950/30 sm:p-6">
      <SectionTitle icon={FileLock2} title="정책 주입/수정" subtitle="xattr user.cafs.policy 설정" />
      <form onSubmit={onSubmit} className="mt-5 space-y-4">
        <label className="block">
          <span className="text-sm font-medium text-slate-300">대상 종류</span>
          <div className="mt-2 grid grid-cols-2 gap-2">
            <button
              type="button"
              onClick={() => {
                setTargetKind("file");
                update("target_file", "");
              }}
              className={`flex items-center justify-center gap-2 rounded-lg border px-3 py-2 text-sm font-semibold transition ${
                targetKind === "file"
                  ? "border-sky-400 bg-sky-400/10 text-sky-100"
                  : "border-slate-700 bg-slate-950/60 text-slate-400 hover:border-slate-500"
              }`}
            >
              <File className="h-4 w-4" />
              파일
            </button>
            <button
              type="button"
              onClick={() => {
                setTargetKind("directory");
                update("target_file", "");
              }}
              className={`flex items-center justify-center gap-2 rounded-lg border px-3 py-2 text-sm font-semibold transition ${
                targetKind === "directory"
                  ? "border-sky-400 bg-sky-400/10 text-sky-100"
                  : "border-slate-700 bg-slate-950/60 text-slate-400 hover:border-slate-500"
              }`}
            >
              <Folder className="h-4 w-4" />
              폴더
            </button>
          </div>
          {targetKind === "directory" && (
            <p className="mt-1.5 text-xs text-slate-500">
              폴더에 건 정책은 그 안에 자체 규칙이 없는 파일/하위 폴더에 상속될 수 있습니다.
            </p>
          )}
        </label>
        <label className="block">
          <span className="text-sm font-medium text-slate-300">
            {targetKind === "directory" ? "대상 폴더" : "대상 파일"}
          </span>
          <button
            type="button"
            onClick={() => setIsFileBrowserOpen(true)}
            className="mt-2 flex w-full items-center gap-2 rounded-lg border border-slate-700 bg-slate-950/60 px-3 py-2.5 text-left text-sm text-white transition hover:border-sky-400"
            title={form.target_file || undefined}
          >
            {targetKind === "directory" ? (
              <Folder className="h-4 w-4 shrink-0 text-sky-300" />
            ) : (
              <File className="h-4 w-4 shrink-0 text-sky-300" />
            )}
            <span className={form.target_file ? "min-w-0 flex-1 truncate" : "min-w-0 flex-1 truncate text-slate-500"}>
              {/* 저장은 더 이상 스캔 폴더에 묶여 있지 않다. 스캔 폴더를 먼저 고르라는 안내를 뺀다 */}
              {form.target_file ||
                `서버에서 정책 대상 ${targetKind === "directory" ? "폴더" : "파일"} 선택`}
            </span>
          </button>
        </label>
        <TextInput label="정책 ID" value={form.rule_id} onChange={(value) => update("rule_id", value)} placeholder="night_hide" />
        <PolicyModeSelector value={form.mode} onChange={(value) => update("mode", value)} />
        <TimeRangeSelector
          startValue={form.start}
          endValue={form.end}
          onChange={(nextStart, nextEnd) => {
            onChange((prev) => ({
              ...prev,
              start: nextStart,
              end: nextEnd,
              weekdays: normalizeScheduleWeekdays(prev.weekdays, nextStart, nextEnd),
              time_modified: true
            }));
          }}
        />
        <WeekdaySelector
          value={form.weekdays}
          startValue={form.start}
          endValue={form.end}
          onChange={(value) => update("weekdays", value)}
        />
        <MultiContextSelector
          label="Wi-Fi 문맥"
          value={form.wifi}
          onChange={(value) => update("wifi", value)}
          emptyText="감지된 Wi-Fi가 없습니다."
          options={wifiOptions.map((item, index) => ({
            key: `${item.bssid}-${index}`,
            value: item.bssid,
            label: `${item.ssid || "Unknown SSID"} / ${item.bssid}`
          }))}
        />
        <MultiContextSelector
          label="Bluetooth 문맥"
          value={form.bt}
          onChange={(value) => update("bt", value)}
          emptyText="감지된 Bluetooth 장치가 없습니다."
          options={btOptions.map((item, index) => ({
            key: `${item.mac}-${index}`,
            value: item.mac,
            label: `${item.name ? `${item.name} (${item.mac})` : item.mac} / RSSI ${item.rssi}`
          }))}
        />
        <MultiContextSelector
          label="Process 문맥"
          value={form.process}
          onChange={(value) => update("process", value)}
          emptyText="감지된 실행 프로그램이 없습니다."
          options={processOptions.map((item, index) => ({
            key: `${item.path || item.name}-${item.pid}-${index}`,
            value: item.path,
            label: `${item.name || "Unknown Process"} / PID ${item.pid}${item.process_count > 1 ? ` 외 ${item.process_count - 1}개` : ""} / ${item.path}`
          }))}
        />
        <MultiContextSelector
          label="Network 문맥"
          value={form.network}
          onChange={(value) => update("network", value)}
          emptyText="감지된 망 정보가 없습니다."
          options={networkOptions}
        />
        <MultiContextSelector
          label="Device 문맥"
          value={form.device}
          onChange={(value) => update("device", value)}
          emptyText="감지된 장치가 없습니다."
          options={deviceOptions}
        />
        <button
          type="button"
          onClick={onToggleHiddenProcesses}
          className="inline-flex w-full items-center justify-center gap-2 rounded-lg border border-sky-400/40 px-3 py-2 text-sm font-semibold text-sky-100 transition hover:bg-sky-400/10"
        >
          {showHiddenProcesses ? <EyeOff className="h-4 w-4" /> : <Eye className="h-4 w-4" />}
          {showHiddenProcesses ? "프로세스 기본 목록만 보기" : `숨긴 프로세스 더보기 (${(context.hidden_processes || []).length})`}
        </button>
        <SelectInput
          label="Action"
          value={form.action}
          onChange={(value) => onChange((prev) => ({
            ...prev,
            action: value,
            hide: value === "deny" ? prev.hide : false,
            auto_close: value === "auto_run" ? prev.auto_close : false
          }))}
        >
          {ACTIONS.map((action) => (
            <option key={action} value={action}>{action}</option>
          ))}
        </SelectInput>
        {form.action === "deny" && (
          <label className="flex items-center gap-3 rounded-lg border border-slate-700 bg-slate-950/40 px-3 py-3 text-sm text-slate-200">
            <input
              type="checkbox"
              checked={form.hide}
              onChange={(event) => update("hide", event.target.checked)}
              className="h-4 w-4 rounded border-slate-600 bg-slate-950 text-sky-400 focus:ring-sky-400/30"
            />
            접근 차단 시 파일 목록에서도 숨기기
          </label>
        )}
        {form.action === "auto_run" && (
          <label className="flex items-center gap-3 rounded-lg border border-slate-700 bg-slate-950/40 px-3 py-3 text-sm text-slate-200">
            <input
              type="checkbox"
              checked={form.auto_close}
              onChange={(event) => update("auto_close", event.target.checked)}
              className="h-4 w-4 rounded border-slate-600 bg-slate-950 text-sky-400 focus:ring-sky-400/30"
            />
            문맥 이탈 시 자동으로 닫기
          </label>
        )}
        <button
          type="submit"
          disabled={loading}
          className="flex w-full items-center justify-center gap-2 rounded-lg bg-sky-400 px-4 py-3 text-sm font-bold text-slate-950 transition hover:bg-sky-300 disabled:cursor-not-allowed disabled:opacity-60"
        >
          {loading && <Loader2 className="h-4 w-4 animate-spin" />}
          정책 저장
        </button>
      </form>
      <ServerFileBrowserModal
        isOpen={isFileBrowserOpen}
        mode={targetKind}
        initialPath={policyRoot}
        onClose={() => setIsFileBrowserOpen(false)}
        onSelect={(file) => {
          onTargetSelect(file);
          setIsFileBrowserOpen(false);
        }}
      />
    </section>
  );
}

function ServerFileBrowserModal({
  isOpen,
  mode = "file",
  initialPath = "",
  onClose,
  onSelect
}) {
  const [browserData, setBrowserData] = useState(null);
  const [currentBrowserPath, setCurrentBrowserPath] = useState("");
  const [selectedFile, setSelectedFile] = useState(null);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState("");

  const loadPath = useCallback(async (path = "") => {
    const nextPath = path || "";
    setCurrentBrowserPath(nextPath);
    setLoading(true);
    setError("");

    try {
      const response = await fetch(`${API_BASE_URL}/files?path=${encodeURIComponent(nextPath)}`, {
        cache: "no-store",
        credentials: "include"
      });
      const data = await response.json().catch(() => ({}));
      if (!response.ok) {
        throw new Error(data.error || "파일 목록 조회에 실패했습니다.");
      }

      setBrowserData(data);
      setSelectedFile(null);
    } catch (loadError) {
      setError(loadError.message);
    } finally {
      setLoading(false);
    }
  }, []);

  useEffect(() => {
    if (isOpen) {
      loadPath(initialPath || "");
    } else {
      setBrowserData(null);
      setCurrentBrowserPath("");
      setSelectedFile(null);
      setError("");
    }
  }, [initialPath, isOpen, loadPath]);

  useEffect(() => {
    if (!isOpen) return undefined;

    const onKeyDown = (event) => {
      if (event.key === "Escape") {
        onClose();
      }
    };

    window.addEventListener("keydown", onKeyDown);
    return () => window.removeEventListener("keydown", onKeyDown);
  }, [isOpen, onClose]);

  if (!isOpen) return null;

  const currentPath = browserData?.current_path || currentBrowserPath;
  const currentAbsolutePath = browserData?.current_absolute_path || "";
  const parentPath = browserData?.parent_path;
  const items = browserData?.items || [];
  const isDirectoryMode = mode === "directory";

  const chooseFile = (file) => {
    if (isDirectoryMode || !file?.selectable) return;
    setSelectedFile(file);
  };

  const confirmSelection = () => {
    if (isDirectoryMode && currentAbsolutePath) {
      onSelect({
        absolute_path: currentAbsolutePath,
        path: currentPath,
        type: "directory"
      });
    } else if (selectedFile) {
      onSelect(selectedFile);
    }
  };

  return (
    <div
      className="fixed inset-0 z-50 flex items-center justify-center bg-slate-950/75 px-4 py-6"
      onMouseDown={(event) => {
        if (event.target === event.currentTarget) onClose();
      }}
    >
      <div className="flex max-h-[86vh] w-full max-w-3xl flex-col rounded-lg border border-caafs-line bg-caafs-panel shadow-2xl shadow-slate-950/60">
        <div className="flex items-center gap-3 border-b border-slate-700 px-5 py-4">
          <FolderSearch className="h-5 w-5 text-sky-200" />
          <div className="min-w-0">
            <h2 className="font-bold text-white">{isDirectoryMode ? "서버 폴더 선택" : "서버 파일 선택"}</h2>
            <p className="truncate text-sm text-slate-400">현재 위치: /{currentPath}</p>
          </div>
          <button
            type="button"
            onClick={onClose}
            className="ml-auto rounded-md border border-slate-700 p-2 text-slate-200 transition hover:bg-slate-800"
          >
            <X className="h-4 w-4" />
          </button>
        </div>

        <div className="flex min-h-0 flex-1 flex-col gap-3 p-5">
          <div className="flex items-center gap-2">
            <button
              type="button"
              onClick={() => parentPath !== null && loadPath(parentPath || "")}
              disabled={loading || parentPath === null || parentPath === undefined}
              className="inline-flex items-center gap-2 rounded-md border border-slate-700 px-3 py-2 text-sm font-semibold text-slate-100 transition hover:bg-slate-800 disabled:cursor-not-allowed disabled:opacity-45"
            >
              <ChevronUp className="h-4 w-4" />
              상위 폴더
            </button>
            {loading && (
              <span className="inline-flex items-center gap-2 text-sm text-sky-100">
                <Loader2 className="h-4 w-4 animate-spin" />
                파일 목록을 불러오는 중...
              </span>
            )}
          </div>

          {error && (
            <div className="rounded-lg border border-red-400/40 bg-red-500/10 px-4 py-3 text-sm text-red-100">
              <p>{error}</p>
              <button
                type="button"
                onClick={() => loadPath(currentBrowserPath)}
                className="mt-2 rounded-md border border-red-300/40 px-3 py-1.5 text-xs font-semibold transition hover:bg-red-500/20"
              >
                다시 시도
              </button>
            </div>
          )}

          {!error && (
            <div className="min-h-72 overflow-hidden rounded-lg border border-slate-700">
              <div className="max-h-[46vh] overflow-y-auto">
                {items.length === 0 && !loading ? (
                  <p className="px-4 py-10 text-center text-sm text-slate-400">이 폴더에는 표시할 파일이 없습니다.</p>
                ) : (
                  items.map((item) => {
                    const isDirectory = item.type === "directory";
                    const isSelected = selectedFile?.absolute_path === item.absolute_path;
                    return (
                      <button
                        type="button"
                        key={`${item.type}-${item.path}`}
                        onClick={() => (isDirectory ? setSelectedFile(null) : chooseFile(item))}
                        onDoubleClick={() => {
                          if (isDirectory) {
                            loadPath(item.path);
                          } else if (!isDirectoryMode) {
                            onSelect(item);
                          }
                        }}
                        className={`grid w-full grid-cols-[auto_minmax(0,1fr)_auto] items-center gap-3 border-b border-slate-800 px-4 py-3 text-left text-sm transition last:border-b-0 hover:bg-slate-800/70 ${isSelected ? "bg-sky-500/15" : "bg-caafs-panel2/40"}`}
                      >
                        {isDirectory ? <Folder className="h-5 w-5 text-sky-200" /> : <File className="h-5 w-5 text-slate-300" />}
                        <span className="min-w-0">
                          <span className="block truncate font-semibold text-slate-100">{item.name}</span>
                          <span className="block truncate text-xs text-slate-500">
                            {isDirectory ? "directory" : `${formatFileSize(item.size)} · ${formatModifiedAt(item.modified_at)}`}
                          </span>
                        </span>
                        {isDirectory ? (
                          <span className="rounded-md border border-sky-400/30 px-2 py-1 text-xs text-sky-100">열기</span>
                        ) : (
                          <span className="flex items-center gap-2 text-xs text-slate-400">
                            {isSelected && <Check className="h-4 w-4 text-sky-200" />}
                            선택
                          </span>
                        )}
                      </button>
                    );
                  })
                )}
              </div>
            </div>
          )}

          <div className="rounded-lg border border-slate-700 bg-slate-950/40 px-3 py-2 text-sm text-slate-300">
            {isDirectoryMode ? "선택할 폴더" : "선택한 파일"}:{" "}
            <span className="break-all text-sky-100">
              {isDirectoryMode ? currentAbsolutePath || "-" : selectedFile?.absolute_path || "-"}
            </span>
          </div>
        </div>

        <div className="flex justify-end gap-2 border-t border-slate-700 px-5 py-4">
          <button
            type="button"
            onClick={onClose}
            className="rounded-lg border border-slate-700 px-4 py-2 text-sm font-semibold text-slate-100 transition hover:bg-slate-800"
          >
            취소
          </button>
          <button
            type="button"
            onClick={confirmSelection}
            disabled={isDirectoryMode ? !currentAbsolutePath : !selectedFile}
            className="inline-flex items-center gap-2 rounded-lg bg-sky-400 px-4 py-2 text-sm font-bold text-slate-950 transition hover:bg-sky-300 disabled:cursor-not-allowed disabled:opacity-50"
          >
            <Check className="h-4 w-4" />
            {isDirectoryMode ? "현재 폴더 선택" : "파일 선택"}
          </button>
        </div>
      </div>
    </div>
  );
}

function PolicyTable({ policies, scanRootPolicy, scanPath, loading, onScanPathChange, onScan, onCreate, onEdit, onDelete }) {
  const [isFolderBrowserOpen, setIsFolderBrowserOpen] = useState(false);

  return (
    <section className="rounded-2xl border border-caafs-line bg-caafs-panel/90 p-5 shadow-2xl shadow-slate-950/30 sm:p-6">
      <div className="flex flex-col gap-4 lg:flex-row lg:items-end lg:justify-between">
        <SectionTitle icon={Database} title="정책 스캔 및 관리" subtitle="폴더 내 파일/폴더별 xattr 정책 조회" />
        <div className="flex w-full flex-col gap-2 sm:flex-row lg:max-w-2xl">
          <button
            type="button"
            onClick={() => setIsFolderBrowserOpen(true)}
            className="min-w-0 flex-1 truncate rounded-lg border border-slate-700 bg-slate-950/60 px-3 py-2.5 text-left text-sm text-white transition hover:border-sky-400"
            title={scanPath || undefined}
          >
            {scanPath || <span className="text-slate-500">서버에서 스캔 폴더 선택</span>}
          </button>
          <button
            onClick={onScan}
            disabled={loading.policies || !scanPath}
            className="inline-flex items-center justify-center gap-2 rounded-lg bg-sky-500 px-4 py-2.5 text-sm font-bold text-white transition hover:bg-sky-400 disabled:cursor-not-allowed disabled:opacity-60"
          >
            {loading.policies ? <Loader2 className="h-4 w-4 animate-spin" /> : <FolderSearch className="h-4 w-4" />}
            스캔
          </button>
        </div>
      </div>

      {scanRootPolicy && (
        <div className="mt-4 flex items-start gap-2 rounded-lg border border-amber-400/40 bg-amber-400/10 px-3 py-2.5 text-sm text-amber-100">
          <Folder className="mt-0.5 h-4 w-4 shrink-0" />
          <span>
            이 폴더 자체에 지금{" "}
            <strong>{scanRootPolicy.action === "deny" && scanRootPolicy.hide ? "deny + hide" : scanRootPolicy.action}</strong>
            {" "}정책이 적용 중입니다 (rule_id: {scanRootPolicy.rule_id}). {scanRootPolicy.note}
          </span>
        </div>
      )}
      <p className="mt-2 text-xs text-slate-500">
        "지금 상태"는 FUSE가 실제로 판정하기 전 웹 UI의 예측일 뿐입니다 — 실제 동작과 다를 수 있습니다.
      </p>

      <div className="mt-3 overflow-hidden rounded-lg border border-slate-700">
        <div className="overflow-x-auto">
          <table className="min-w-full divide-y divide-slate-700 text-left text-sm">
            <thead className="sticky top-0 z-10 bg-slate-950 text-xs uppercase tracking-wider text-slate-400">
              <tr>
                <th className="px-4 py-3">파일</th>
                <th className="px-4 py-3">Rule ID</th>
                <th className="px-4 py-3">Start</th>
                <th className="px-4 py-3">End</th>
                <th className="px-4 py-3">요일</th>
                <th className="px-4 py-3">Wi-Fi</th>
                <th className="px-4 py-3">BT</th>
                <th className="px-4 py-3">Process</th>
                <th className="px-4 py-3">Network</th>
                <th className="px-4 py-3">Device</th>
                <th className="px-4 py-3">Action</th>
                <th className="px-4 py-3">지금 상태</th>
                <th className="px-4 py-3 text-right">관리</th>
              </tr>
            </thead>
            <tbody className="divide-y divide-slate-800 bg-caafs-panel2/40">
              {policies.length === 0 ? (
                <tr>
                  <td colSpan="13" className="px-4 py-10 text-center text-slate-400">
                    표시할 정책이 없습니다. 서버 폴더를 선택하고 스캔하세요.
                  </td>
                </tr>
              ) : (
                policies.map((policy, index) => {
                  const targetFile = policy.target_file || policy.path || policy.file_path;
                  const isDirectory = policy.target_type === "directory";
                  const hasDirectPolicy = policy.policy_state === "direct" || Boolean(policy.rule_id);
                  return (
                    <tr key={`${targetFile}-${index}`} className="align-top text-slate-200">
                      <td className="max-w-xs px-4 py-3 text-sky-100">
                        <span className="flex items-center gap-1.5">
                          {isDirectory ? (
                            <Folder className="h-3.5 w-3.5 shrink-0 text-amber-300" />
                          ) : (
                            <File className="h-3.5 w-3.5 shrink-0 text-slate-400" />
                          )}
                          <span className="truncate">{policy.file_name || targetFile}</span>
                        </span>
                      </td>
                      <td className="px-4 py-3">
                        {hasDirectPolicy ? policy.rule_id || "-" : (
                          <span className="text-slate-400">
                            {policy.policy_state === "inherited" ? `상속 · ${policy.inherited_rule_id || "조건부"}` : "정책 없음"}
                          </span>
                        )}
                      </td>
                      <td className="px-4 py-3">{policy.start_t || policy.start || "-"}</td>
                      <td className="px-4 py-3">{policy.end_t || policy.end || "-"}</td>
                      <td className="px-4 py-3 whitespace-nowrap">{formatWeekdays(policy.weekdays)}</td>
                      <td className="px-4 py-3">{formatContextCondition(policy.wifi)}</td>
                      <td className="px-4 py-3">{formatContextCondition(policy.bt)}</td>
                      <td className="max-w-xs break-all px-4 py-3">{formatContextCondition(policy.process)}</td>
                      <td className="max-w-xs break-all px-4 py-3">{formatContextCondition(policy.network)}</td>
                      <td className="max-w-xs break-all px-4 py-3">{formatContextCondition(policy.device)}</td>
                      <td className="px-4 py-3">
                        <span className="rounded-full bg-sky-400/10 px-2 py-1 text-xs font-semibold text-sky-100">
                          {hasDirectPolicy
                            ? (policy.action === "deny" && policy.hide ? "deny + hide" : policy.action || "-")
                            : (policy.effective_action
                                ? `${policy.effective_action}${policy.effective_hide ? " + hide" : ""} (상속)`
                                : policy.policy_state === "inherited" ? "조건부 상속" : "-")}
                        </span>
                      </td>
                      <td className="px-4 py-3">
                        <PriorityStatusBadge policy={policy} />
                      </td>
                      <td className="px-4 py-3 text-right">
                        <div className="flex justify-end gap-2">
                          {hasDirectPolicy ? (
                            <>
                          <button
                            onClick={() => onEdit(policy)}
                            className="inline-flex items-center justify-center gap-1.5 rounded-lg border border-sky-400/40 bg-sky-500/10 px-3 py-1.5 text-xs font-semibold text-sky-100 transition hover:bg-sky-500/20"
                          >
                            <Pencil className="h-3.5 w-3.5" />
                            수정
                          </button>
                          <button
                            onClick={() => onDelete(targetFile, policy.rule_id)}
                            disabled={loading.delete === `${targetFile}:${policy.rule_id || ""}`}
                            className="inline-flex items-center justify-center gap-1.5 rounded-lg border border-red-400/40 bg-red-500/10 px-3 py-1.5 text-xs font-semibold text-red-100 transition hover:bg-red-500/20 disabled:cursor-not-allowed disabled:opacity-60"
                          >
                            {loading.delete === `${targetFile}:${policy.rule_id || ""}` ? <Loader2 className="h-3.5 w-3.5 animate-spin" /> : <Trash2 className="h-3.5 w-3.5" />}
                            삭제
                          </button>
                            </>
                          ) : (
                            <button
                              onClick={() => onCreate(policy)}
                              className="inline-flex items-center justify-center gap-1.5 rounded-lg border border-emerald-400/40 bg-emerald-500/10 px-3 py-1.5 text-xs font-semibold text-emerald-100 transition hover:bg-emerald-500/20"
                            >
                              <Plus className="h-3.5 w-3.5" />
                              정책 추가
                            </button>
                          )}
                        </div>
                      </td>
                    </tr>
                  );
                })
              )}
            </tbody>
          </table>
        </div>
      </div>
      <ServerFileBrowserModal
        isOpen={isFolderBrowserOpen}
        mode="directory"
        initialPath={scanPath}
        onClose={() => setIsFolderBrowserOpen(false)}
        onSelect={(folder) => {
          onScanPathChange(folder.absolute_path);
          setIsFolderBrowserOpen(false);
        }}
      />
    </section>
  );
}

function PriorityStatusBadge({ policy }) {
  if (policy.policy_state === "none") {
    return (
      <span className="rounded-full bg-slate-700/40 px-2 py-1 text-xs font-semibold text-slate-300">
        직접 정책 없음
      </span>
    );
  }

  if (policy.policy_state === "inherited") {
    return policy.effective_action ? (
      <span
        className="rounded-full bg-amber-500/10 px-2 py-1 text-xs font-semibold text-amber-200"
        title={`상속 출처: ${policy.inherited_from || "-"}`}
      >
        상속 적용 중
      </span>
    ) : (
      <span
        className="rounded-full bg-slate-700/40 px-2 py-1 text-xs font-semibold text-slate-300"
        title={`상속 출처: ${policy.inherited_from || "-"}`}
      >
        조건부 상속
      </span>
    );
  }

  if (policy.parse_error) {
    return (
      <span className="rounded-full bg-red-500/10 px-2 py-1 text-xs font-semibold text-red-200">
        ⚠ 파싱 실패
      </span>
    );
  }

  if (policy.action === "auto_run") {
    return policy.context_match_now ? (
      <span className="rounded-full bg-sky-400/10 px-2 py-1 text-xs font-semibold text-sky-100">
        🔁 문맥 일치
      </span>
    ) : (
      <span className="rounded-full bg-slate-700/40 px-2 py-1 text-xs font-semibold text-slate-400">
        ⏸ 대기
      </span>
    );
  }

  if (!policy.context_match_now) {
    return (
      <span className="rounded-full bg-slate-700/40 px-2 py-1 text-xs font-semibold text-slate-400">
        ⏸ 조건 불일치
      </span>
    );
  }

  if (policy.effective_now) {
    return (
      <span className="rounded-full bg-emerald-500/10 px-2 py-1 text-xs font-semibold text-emerald-200">
        ✅ 지금 적용 중
      </span>
    );
  }

  const winner = policy.overridden_by;
  return (
    <span
      className="rounded-full bg-orange-500/10 px-2 py-1 text-xs font-semibold text-orange-200"
      title={winner ? `${winner.rule_id} (${winner.action})에 의해 덮어써짐` : undefined}
    >
      ⛔ 덮어써짐{winner ? ` → ${winner.rule_id}` : ""}
    </span>
  );
}

function SectionTitle({ icon: Icon, title, subtitle, loading }) {
  return (
    <div className="flex items-center gap-3">
      <div className="flex h-10 w-10 items-center justify-center rounded-lg border border-sky-400/30 bg-sky-400/10 text-sky-200">
        {loading ? <Loader2 className="h-5 w-5 animate-spin" /> : <Icon className="h-5 w-5" />}
      </div>
      <div>
        <h2 className="font-bold text-white">{title}</h2>
        <p className="text-sm text-slate-400">{subtitle}</p>
      </div>
    </div>
  );
}

function TextInput({ label, value, onChange, placeholder }) {
  return (
    <label className="block">
      <span className="text-sm font-medium text-slate-300">{label}</span>
      <input
        value={value}
        onChange={(event) => onChange(event.target.value)}
        placeholder={placeholder}
        className="mt-2 w-full rounded-lg border border-slate-700 bg-slate-950/60 px-3 py-2.5 text-sm text-white outline-none transition placeholder:text-slate-500 focus:border-sky-400 focus:ring-2 focus:ring-sky-400/20"
      />
    </label>
  );
}

function PolicyModeSelector({ value, onChange }) {
  const mode = normalizePolicyMode(value);
  return (
    <fieldset className="block">
      <span className="text-sm font-medium text-slate-300">정책 적용 기준</span>
      <div className="mt-2 grid grid-cols-2 gap-1 rounded-lg border border-slate-700 bg-slate-950/60 p-1 text-sm font-semibold">
        <button type="button" onClick={() => onChange(POLICY_MODE_MATCH)} className={`rounded-md px-2 py-2 transition ${mode === POLICY_MODE_MATCH ? "bg-sky-400 text-slate-950" : "text-slate-400 hover:text-slate-100"}`}>
          모든 조건을 만족할 때 적용
        </button>
        <button type="button" onClick={() => onChange(POLICY_MODE_MISMATCH)} className={`rounded-md px-2 py-2 transition ${mode === POLICY_MODE_MISMATCH ? "bg-sky-400 text-slate-950" : "text-slate-400 hover:text-slate-100"}`}>
          조건 중 하나라도 만족하지 않으면 적용
        </button>
      </div>
    </fieldset>
  );
}

function WeekdaySelector({ value, onChange }) {
  const { days } = parseScheduleWeekdays(value);
  const selectedDays = new Set(days);
  const toggleDay = (day) => {
    const nextDays = new Set(selectedDays);
    if (nextDays.has(String(day))) nextDays.delete(String(day));
    else nextDays.add(String(day));
    const nextValue = [...nextDays].sort((a, b) => Number(a) - Number(b));
    onChange(nextValue.join(",") || EMPTY_CONTEXT_VALUE);
  };

  return (
    <fieldset className="block">
      <div className="flex items-center gap-2">
        <span className="text-sm font-medium text-slate-300">요일 문맥</span>
        <span className="text-xs text-slate-500">선택하지 않으면 모든 요일</span>
      </div>
      <div className="mt-2 grid grid-cols-7 gap-1.5 rounded-lg border border-slate-700 bg-slate-950/60 p-2">
        {WEEKDAY_LABELS.map((label, index) => {
          const day = String(index + 1);
          return (
            <label key={day} className="flex cursor-pointer flex-col items-center gap-1 rounded-md px-1 py-2 text-xs text-slate-200 transition hover:bg-slate-800/80">
              <input type="checkbox" checked={selectedDays.has(day)} onChange={() => toggleDay(day)} className="h-4 w-4 rounded border-slate-600 bg-slate-900 text-sky-400 focus:ring-sky-400/30" />
              {label}
            </label>
          );
        })}
      </div>
    </fieldset>
  );
}

function ClickTimePicker({ label, value, isEnd, disabled = false, onChange }) {
  const [parts, setParts] = useState(() => pickerTimeParts(value, isEnd));

  useEffect(() => {
    setParts(pickerTimeParts(value, isEnd));
  }, [value, isEnd]);

  const updatePart = (field, nextValue) => {
    const nextParts = { ...parts, [field]: nextValue };
    setParts(nextParts);
    const serialized = serializePickerTime(nextParts);
    if (serialized) onChange(serialized);
  };

  if (disabled) {
    return (
      <div className="rounded-md border border-slate-700 bg-slate-950/60 px-3 py-2 text-sm text-slate-300" aria-label={label}>
        {timeInputValue(value, isEnd) || "시간 미설정"}
      </div>
    );
  }

  return (
    <fieldset className="grid grid-cols-3 gap-1.5" aria-label={label}>
      <legend className="sr-only">{label}</legend>
      <label className="sr-only" htmlFor={`${label}-period`}>{label} 오전/오후</label>
      <select
        id={`${label}-period`}
        value={parts.period}
        onChange={(event) => updatePart("period", event.target.value)}
        className="min-w-0 rounded-md border border-slate-700 bg-slate-950/60 px-2 py-2 text-sm text-white outline-none transition focus:border-sky-400 focus:ring-2 focus:ring-sky-400/20"
      >
        <option value="">오전/오후</option>
        <option value="AM">오전</option>
        <option value="PM">오후</option>
      </select>
      <label className="sr-only" htmlFor={`${label}-hour`}>{label} 시</label>
      <select
        id={`${label}-hour`}
        value={parts.hour}
        onChange={(event) => updatePart("hour", event.target.value)}
        className="min-w-0 rounded-md border border-slate-700 bg-slate-950/60 px-2 py-2 text-sm text-white outline-none transition focus:border-sky-400 focus:ring-2 focus:ring-sky-400/20"
      >
        <option value="">시</option>
        {PICKER_HOURS.map((hour) => <option key={hour} value={hour}>{hour}시</option>)}
      </select>
      <label className="sr-only" htmlFor={`${label}-minute`}>{label} 분</label>
      <select
        id={`${label}-minute`}
        value={parts.minute}
        onChange={(event) => updatePart("minute", event.target.value)}
        className="min-w-0 rounded-md border border-slate-700 bg-slate-950/60 px-2 py-2 text-sm text-white outline-none transition focus:border-sky-400 focus:ring-2 focus:ring-sky-400/20"
      >
        <option value="">분</option>
        {PICKER_MINUTES.map((minute) => <option key={minute} value={minute}>{minute}분</option>)}
      </select>
    </fieldset>
  );
}

function TimeRangeSelector({ startValue, endValue, onChange }) {
  const startItems = splitTimeValue(startValue);
  const endItems = splitTimeValue(endValue);
  const isNoCondition = startItems.length === 0 && endItems.length === 0;
  const rowCount = Math.max(startItems.length, endItems.length, 1);
  const sourceRows = Array.from({ length: rowCount }, (_, index) => ({
    start: startItems[index] || "",
    end: endItems[index] || ""
  }));
  const [draftRows, setDraftRows] = useState(sourceRows);
  const noConditionSelected = isNoCondition && draftRows.length === 0;
  const rows = noConditionSelected ? sourceRows : draftRows;

  useEffect(() => {
    setDraftRows(isNoCondition ? [] : sourceRows);
  }, [startValue, endValue]);

  const commitRows = (nextRows) => {
    setDraftRows(nextRows);

    const cleanedRows = nextRows
      .map((row) => ({ start: row.start.trim(), end: row.end.trim() }))
      .filter((row) => row.start && row.end);

    if (nextRows.length === 0) {
      onChange(EMPTY_CONTEXT_VALUE, EMPTY_CONTEXT_VALUE);
      return;
    }

    if (cleanedRows.length !== nextRows.length) return;

    onChange(
      cleanedRows.map((row) => row.start).join(","),
      cleanedRows.map((row) => row.end).join(",")
    );
  };

  const updateRow = (index, field, nextValue) => {
    const nextRows = rows.map((row, rowIndex) => (
      rowIndex === index ? { ...row, [field]: nextValue } : row
    ));
    commitRows(nextRows);
  };

  const convertLegacyRow = (index) => {
    commitRows(rows.map((row, rowIndex) => (
      rowIndex === index ? convertLegacyRange(row) : row
    )));
  };

  const addRow = () => {
    setDraftRows([...(noConditionSelected ? [] : rows), { start: "", end: "" }]);
  };

  const removeRow = (index) => {
    commitRows(rows.filter((_, rowIndex) => rowIndex !== index));
  };

  const isOvernightRange = (row) => {
    const start = timeInputValue(row.start, false);
    const end = timeInputValue(row.end, true);
    return /^\d{2}:\d{2}$/.test(start) && /^\d{2}:\d{2}$/.test(end) && start > end;
  };

  return (
    <fieldset className="block">
      <div className="flex items-center gap-2">
        <span className="text-sm font-medium text-slate-300">시간 문맥</span>
        <span className="ml-auto rounded-full bg-sky-400/10 px-2 py-0.5 text-xs text-sky-100">
          {noConditionSelected ? 0 : rows.filter((row) => row.start && row.end).length}
        </span>
      </div>
      <div className="mt-2 space-y-2 rounded-lg border border-slate-700 bg-slate-950/60 p-2">
        <p className="px-2 text-xs text-slate-500">오전/오후, 시, 분을 클릭해 설정합니다. 새 시간은 30분 단위(:00, :30)로 저장됩니다.</p>
        <label className="flex cursor-pointer items-center gap-2 rounded-md px-2 py-2 text-sm text-slate-200 transition hover:bg-slate-800/80">
          <input
            type="checkbox"
            checked={noConditionSelected}
            onChange={() => {
              setDraftRows([]);
              onChange(EMPTY_CONTEXT_VALUE, EMPTY_CONTEXT_VALUE);
            }}
            className="h-4 w-4 rounded border-slate-600 bg-slate-900 text-sky-400 focus:ring-sky-400/30"
          />
          선택 안 함
        </label>
        {!noConditionSelected && rows.map((row, index) => (
          <div key={`time-range-${index}`} className="rounded-md border border-slate-800 bg-slate-950/40 p-2">
            <div className="grid gap-2 sm:grid-cols-[1fr_1fr_auto]">
            <div>
              <ClickTimePicker
                label={`시간 구간 ${index + 1} 시작`}
                value={row.start}
                isEnd={false}
                disabled={isLegacyHour(row.start) || isLegacyHour(row.end)}
                onChange={(value) => updateRow(index, "start", value)}
              />
              {isLegacyHour(row.start) && <p className="mt-1 text-xs text-slate-500">기존 의미: {timeInputValue(row.start, false)}</p>}
            </div>
            <div>
              <ClickTimePicker
                label={`시간 구간 ${index + 1} 종료`}
                value={row.end}
                isEnd
                disabled={isLegacyHour(row.start) || isLegacyHour(row.end)}
                onChange={(value) => updateRow(index, "end", value)}
              />
              {isLegacyHour(row.end) && <p className="mt-1 text-xs text-slate-500">기존 의미: {String(Number(row.end)).padStart(2, "0")}:59</p>}
            </div>
            <button
              type="button"
              onClick={() => removeRow(index)}
              className="rounded-md border border-red-400/40 px-3 py-2 text-sm font-semibold text-red-100 transition hover:bg-red-500/20"
            >
              삭제
            </button>
            </div>
            {isOvernightRange(row) && (
              <p className="mt-2 px-1 text-xs text-sky-200">자정을 넘어 다음 날까지 적용됩니다.</p>
            )}
            {(isLegacyHour(row.start) || isLegacyHour(row.end)) && (
              <div className="mt-2 flex flex-wrap items-center gap-2 rounded-md border border-amber-400/30 bg-amber-400/5 px-2 py-2 text-xs text-amber-100">
                <span>기존 범위({timeInputValue(row.start, false)}~{timeInputValue(row.end, true)})를 새 30분 단위로 바꾸면 종료가 {convertLegacyRange(row).end}가 되어 범위가 줄어듭니다.</span>
                <button type="button" onClick={() => convertLegacyRow(index)} className="rounded border border-amber-300/50 px-2 py-1 font-semibold hover:bg-amber-300/10">30분 단위로 변경</button>
              </div>
            )}
          </div>
        ))}
        <button
          type="button"
          onClick={addRow}
          className="w-full rounded-md border border-sky-400/40 px-3 py-2 text-sm font-semibold text-sky-100 transition hover:bg-sky-400/10"
        >
          시간 구간 추가
        </button>
      </div>
    </fieldset>
  );
}

function MultiContextSelector({ label, value, onChange, options, emptyText }) {
  const { values: selectedValues } = parseContextCondition(value);
  const selectedSet = new Set(selectedValues);

  const updateSelectedValues = (nextValues) => {
    onChange(serializeContextCondition(nextValues));
  };

  const toggleValue = (optionValue) => {
    if (selectedSet.has(optionValue)) {
      updateSelectedValues(selectedValues.filter((item) => item !== optionValue));
      return;
    }

    updateSelectedValues([...selectedValues, optionValue]);
  };

  return (
    <fieldset className="block">
      <div className="flex items-center gap-2">
        <span className="text-sm font-medium text-slate-300">{label}</span>
        <span className="ml-auto rounded-full bg-sky-400/10 px-2 py-0.5 text-xs text-sky-100">
          {selectedValues.length}
        </span>
      </div>
      <div className="mt-2 rounded-lg border border-slate-700 bg-slate-950/60 p-2">
        <label className="flex cursor-pointer items-center gap-2 rounded-md px-2 py-2 text-sm text-slate-200 transition hover:bg-slate-800/80">
          <input
            type="checkbox"
            checked={selectedValues.length === 0}
            onChange={() => updateSelectedValues([])}
            className="h-4 w-4 rounded border-slate-600 bg-slate-900 text-sky-400 focus:ring-sky-400/30"
          />
          선택 안 함
        </label>
        {options.length === 0 ? (
          <p className="px-2 py-3 text-sm text-slate-500">{emptyText}</p>
        ) : (
          <div className="max-h-40 overflow-y-auto pt-1">
            {options.map((option) => (
              <label key={option.key} className="flex cursor-pointer items-start gap-2 rounded-md px-2 py-2 text-sm text-slate-200 transition hover:bg-slate-800/80">
                <input
                  type="checkbox"
                  checked={selectedSet.has(option.value)}
                  onChange={() => toggleValue(option.value)}
                  className="mt-0.5 h-4 w-4 rounded border-slate-600 bg-slate-900 text-sky-400 focus:ring-sky-400/30"
                />
                <span className="min-w-0 break-all">{option.label}</span>
              </label>
            ))}
          </div>
        )}
      </div>
    </fieldset>
  );
}

function SelectInput({ label, value, onChange, children }) {
  return (
    <label className="block">
      <span className="text-sm font-medium text-slate-300">{label}</span>
      <select
        value={value}
        onChange={(event) => onChange(event.target.value)}
        className="mt-2 w-full rounded-lg border border-slate-700 bg-slate-950/60 px-3 py-2.5 text-sm text-white outline-none transition focus:border-sky-400 focus:ring-2 focus:ring-sky-400/20"
      >
        {children}
      </select>
    </label>
  );
}

export default App;
