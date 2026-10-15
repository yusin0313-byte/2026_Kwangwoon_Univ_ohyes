#
# QA-LEVEL: L0
# QA-WHAT:  방 조건(room:) 계산의 파이썬판 — tests/c/test_room_match.c 와 같은 표 + 3상태 판정 + 지문 만들기
# QA-NEEDS: python3 만
# QA-RUN:   make test-python
# QA-COVERS: D20
#
# BSSID 는 첫 바이트가 0x00 인 값을 쓴다(0xAA 같은 값은 로컬 관리 비트가 켜져 있어 빠진다).
import importlib.util
from pathlib import Path
import unittest


REPO_ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = REPO_ROOT / "src" / "room_match.py"
spec = importlib.util.spec_from_file_location("room_match", MODULE_PATH)
room_match = importlib.util.module_from_spec(spec)
spec.loader.exec_module(room_match)

AP1, AP2, AP3, APX = "001122334401", "001122334402", "001122334403", "0011223344ff"
FP_TOKEN = f"room:연구실~보통~{AP1}=-50;{AP2}=-60;{AP3}=-70"


def ctx(stamp, signals):
    """문맥 dict — signals 는 [(BSSID, dBm), ...]"""
    return {"wifi": [{"bssid": b, "signal": s} for b, s in signals], "updated_at": {"wifi": stamp}}


class BssidAndNameTests(unittest.TestCase):
    def test_bssid(self):
        self.assertEqual(AP1, room_match.bssid_normalize("00:11:22:33:44:01"))
        self.assertEqual("00112233440a", room_match.bssid_normalize("00112233440A"))
        for bad in ("00:11:22:33:44", "0011223344zz", "00112233440102"):
            self.assertIsNone(room_match.bssid_normalize(bad), bad)
        self.assertFalse(room_match.bssid_is_locally_administered(AP1))
        self.assertTrue(room_match.bssid_is_locally_administered("zz1122334401"))
        self.assertTrue(room_match.bssid_is_locally_administered("1e39292155d3"))
        self.assertTrue(room_match.bssid_is_locally_administered("aabbccddeeff"))

    def test_range_and_name(self):
        self.assertEqual((8.0, 12.0), room_match.RANGE_THRESHOLDS["좁게"])
        self.assertEqual((10.0, 14.0), room_match.RANGE_THRESHOLDS["보통"])
        self.assertEqual((12.0, 16.0), room_match.RANGE_THRESHOLDS["넓게"])
        self.assertEqual("보통", room_match.range_name("normal"))
        self.assertIsNone(room_match.range_name("크게"))
        self.assertIsNone(room_match.range_name("NORMAL"))
        self.assertTrue(room_match.room_name_is_valid("연구실"))
        for bad in ("", "a:b", "a,b", "a~b", "a\tb", "01234567890123456789012345678901"):
            self.assertFalse(room_match.room_name_is_valid(bad), bad)
        self.assertTrue(room_match.room_name_is_valid("0123456789012345678901234567890"))


class ParseTokenTests(unittest.TestCase):
    def test_valid(self):
        fp = room_match.parse_token(FP_TOKEN)
        self.assertEqual("연구실", fp["name"])
        self.assertEqual((10.0, 14.0), (fp["t_in"], fp["t_out"]))
        self.assertEqual({AP1: -50.0, AP2: -60.0, AP3: -70.0}, fp["aps"])
        fp = room_match.parse_token("room:a~넓게~00:11:22:33:44:0A=-55")
        self.assertEqual({"00112233440a": -55.0}, fp["aps"])
        self.assertEqual(12.0, fp["t_in"])

    def test_locally_administered_is_dropped(self):
        fp = room_match.parse_token(f"room:a~보통~1e39292155d3=-40;{AP1}=-50")
        self.assertEqual([AP1], list(fp["aps"]))
        self.assertIsNone(room_match.parse_token("room:a~보통~1e39292155d3=-40"))

    def test_invalid(self):
        for bad in ("gw:00:11:22:33:44:55", "room:a~보통", f"room:a~보통~{AP1}=-50~x",
                    f"room:~보통~{AP1}=-50", f"room:a~크게~{AP1}=-50", "room:a~보통~",
                    f"room:a~보통~{AP1}", f"room:a~보통~{AP1}=0", f"room:a~보통~{AP1}=-101",
                    f"room:a~보통~{AP1}=-5x", "room:a~보통~zz1122334401=-50",
                    f"room:a~보통~{AP1}=-50;{AP1}=-52", f"room:a~보통~{AP1}=-50 ",
                    f"room:a~NORMAL~{AP1}=-50"):
            self.assertIsNone(room_match.parse_token(bad), bad)

    def test_token_name(self):
        self.assertEqual("연구실", room_match.token_name(FP_TOKEN))
        self.assertEqual("연구실", room_match.token_name("room:연구실@abc123"))
        self.assertIsNone(room_match.token_name("gw:aa"))


class ScanTests(unittest.TestCase):
    def test_scan_from_context(self):
        scan = room_match.scan_from_context(ctx(1, [("00:11:22:33:44:01", -50), ("1e:39:29:21:55:d3", -45),
                                                    ("00:11:22:33:44:02", -60), ("00:11:22:33:44:03", -85)]))
        self.assertEqual({AP1: -50.0, AP2: -60.0}, scan)
        self.assertEqual({}, room_match.scan_from_context(None))

    def test_median(self):
        s0, s1, s2 = {AP1: -50, AP2: -60}, {AP1: -54, AP3: -70}, {AP1: -52, AP2: -62}
        self.assertEqual({AP1: -52, AP2: -61}, room_match.scan_median([s0, s1, s2]))
        self.assertEqual({AP1: -52}, room_match.scan_median([s0, s1]))
        self.assertEqual({AP1: -50, AP2: -60}, room_match.scan_median([s0]))
        self.assertEqual({}, room_match.scan_median([]))


class DistanceTests(unittest.TestCase):
    def test_distance_and_state(self):
        fp = room_match.parse_token(FP_TOKEN)
        d = room_match.distance
        self.assertAlmostEqual(0.0, d(fp, {AP1: -50, AP2: -60, AP3: -70}))
        # 안 보인 AP 는 -90 (tests/c/test_room_match.c 와 같은 표)
        self.assertAlmostEqual(8.0, d(fp, {AP1: -54, AP2: -60}))                # (4+0+20)/3
        self.assertAlmostEqual(13.5, d(fp, {AP1: -54, AP2: -60, APX: -60}))     # (4+0+20+30)/4
        self.assertAlmostEqual(8.0, d(fp, {AP1: -54, AP2: -60, APX: -78}))      # 약한 새 AP 는 안 셈
        self.assertAlmostEqual(80 / 3, d(fp, {}))                               # 30+30+20

        nxt = room_match.next_inside
        self.assertTrue(nxt(False, 29 / 3, fp))
        self.assertFalse(nxt(True, 14.75, fp))
        self.assertTrue(nxt(True, 12.0, fp))
        self.assertFalse(nxt(False, 12.0, fp))
        self.assertTrue(nxt(False, 10.0, fp))
        self.assertFalse(nxt(True, 14.0, fp))


class RoomJudgeTests(unittest.TestCase):
    """tests/c/test_fuse_integration.c 의 test_room_judge_keeps_state_in_between 와 같은 순서."""

    IN = [("00:11:22:33:44:01", -50), ("00:11:22:33:44:02", -60), ("00:11:22:33:44:03", -70)]
    AMB = [("00:11:22:33:44:01", -68), ("00:11:22:33:44:02", -78), ("00:11:22:33:44:03", -70)]
    OUT = [("00:11:22:33:44:01", -75), ("00:11:22:33:44:02", -80), ("00:11:22:33:44:03", -80)]

    def test_keeps_state_in_between(self):
        judge = room_match.RoomJudge()
        token = f"room:통합~보통~{AP1}=-50;{AP2}=-60;{AP3}=-70"
        self.assertTrue(judge.inside(token, ctx(1001, self.IN)))
        self.assertTrue(judge.inside(token, ctx(1001, self.IN)))
        for t in (1002, 1003, 1004):
            self.assertTrue(judge.inside(token, ctx(t, self.AMB)))
        self.assertTrue(judge.inside(token, ctx(1005, self.OUT)))
        self.assertFalse(judge.inside(token, ctx(1006, self.OUT)))
        for t in (1007, 1008, 1009):
            self.assertFalse(judge.inside(token, ctx(t, self.AMB)))
        judge.inside(token, ctx(1010, self.IN))
        self.assertTrue(judge.inside(token, ctx(1011, self.IN)))
        self.assertFalse(judge.inside("room:통합~크게~001122334401=-50", ctx(1011, self.IN)))

    def test_on_judge_called_once_per_new_scan(self):
        # 새 스캔마다 한 번. 같은 스캔(같은 stamp)으로 다시 판정하면 안 부른다.
        # changed 는 처음 판정과 안→밖 전환에서만 True. raw 는 최신 스캔 하나의 거리라 중앙값보다 먼저 OUT 쪽으로 간다
        calls = []
        judge = room_match.RoomJudge(on_judge=lambda fp, inside, info: calls.append((inside, info)))
        token = f"room:통합~보통~{AP1}=-50;{AP2}=-60;{AP3}=-70"
        judge.inside(token, ctx(1001, self.IN))
        judge.inside(token, ctx(1001, self.IN))     # 같은 스캔 — 안 부른다
        judge.inside(token, ctx(1002, self.IN))
        judge.inside(token, ctx(1003, self.OUT))
        judge.inside(token, ctx(1004, self.OUT))
        self.assertEqual([(True, True), (True, False), (True, False), (False, True)],
                         [(inside, info["changed"]) for inside, info in calls])
        info = calls[2][1]                           # 1003: 중앙값은 아직 IN, raw 는 OUT 스캔 하나
        self.assertLess(info["dist"], info["raw"])
        self.assertEqual((3, 3, 1003), (info["seen"], info["total"], info["stamp"]))
        # 1002 는 1001 과 내용이 같다(갱신시각만 다름) → same_as_prev. 1003 은 내용이 바뀌었다
        self.assertEqual([False, True, False, True], [i["same_as_prev"] for _s, i in calls])

    def test_on_judge_counts_missing_fingerprint_aps(self):
        # 지문 AP 3대 중 1대만 방금 스캔에 보이면 seen=1
        calls = []
        judge = room_match.RoomJudge(on_judge=lambda fp, inside, info: calls.append(info))
        token = f"room:통합~보통~{AP1}=-50;{AP2}=-60;{AP3}=-70"
        judge.inside(token, ctx(1001, [("00:11:22:33:44:01", -50)]))
        self.assertEqual((1, 3), (calls[0]["seen"], calls[0]["total"]))


class BuildFingerprintTests(unittest.TestCase):
    def test_uses_only_scans_similar_to_latest(self):
        here = {AP1: -50.0, AP2: -60.0, AP3: -70.0}
        near = {AP1: -52.0, AP2: -61.0, AP3: -70.0}
        hallway = {AP1: -75.0, AP2: -80.0}
        # 최근 것부터: 여기 3회, 그 전은 복도 — 복도는 안 섞인다
        token, used = room_match.build_fingerprint_token("연구실", "보통", [here, near, here, hallway, hallway])
        self.assertEqual(3, used)
        fp = room_match.parse_token(token)
        self.assertEqual("연구실", fp["name"])
        self.assertEqual(-51.0, fp["aps"][AP1])     # (-50-52-50)/3 = -50.67 → 반올림 -51
        self.assertEqual(-60.0, fp["aps"][AP2])     # (-60-61-60)/3 = -60.33 → 반올림 -60
        self.assertEqual(-70.0, fp["aps"][AP3])
        self.assertEqual(3, len(fp["aps"]))

    def test_pending_when_not_enough_similar_scans(self):
        token, used = room_match.build_fingerprint_token(
            "연구실", "보통", [{AP1: -50.0, AP2: -60.0}, {AP1: -80.0}])
        self.assertIsNone(token)
        self.assertEqual(1, used)

    def test_invalid_name_or_range(self):
        with self.assertRaises(ValueError):
            room_match.build_fingerprint_token("a:b", "보통", [{AP1: -50.0}])
        with self.assertRaises(ValueError):
            room_match.build_fingerprint_token("a", "크게", [{AP1: -50.0}])


if __name__ == "__main__":
    unittest.main()
