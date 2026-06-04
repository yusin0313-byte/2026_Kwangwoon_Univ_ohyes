#!/bin/bash
SESSION="caafs"
MOUNT="/tmp/fuse_root"

# 기존 세션 제거 (재실행 시 충돌 방지)
tmux kill-session -t $SESSION 2>/dev/null

# 1번 창: 수집기 (루트 Makefile → context_aggregator)
tmux new-session -d -s $SESSION -n "aggregator"
tmux send-keys -t $SESSION:aggregator "make context_aggregator && ./context_aggregator" Enter

# 2번 창: 헬퍼 (./external_module/ → ext_helper)
tmux new-window -t $SESSION -n "helper"
tmux send-keys -t $SESSION:helper "make -C external_module && ./external_module/ext_helper" Enter

# 3번 창: FUSE (루트 Makefile → fuse_caafs)
tmux new-window -t $SESSION -n "fuse"
tmux send-keys -t $SESSION:fuse "make fuse_caafs && sudo ./fuse_caafs $MOUNT -f -d -s" Enter

# 4번 창: WiFi 감지기 (./detector/ → wifi_detector)
tmux new-window -t $SESSION -n "wifi"
tmux send-keys -t $SESSION:wifi "make -C detector wifi_detector && ./detector/wifi_detector" Enter

# 5번 창: BT 감지기 (./detector/ → bt_detector_dbus)
tmux new-window -t $SESSION -n "bt"
tmux send-keys -t $SESSION:bt "make -C detector bt_detector_dbus && ./detector/bt_detector_dbus" Enter

# 6번 창: 테스트용 (마운트 포인트로 이동)
tmux new-window -t $SESSION -n "test"
tmux send-keys -t $SESSION:test "cd $MOUNT" Enter

# 세션 attach (aggregator 창부터 보임)
tmux attach -t $SESSION