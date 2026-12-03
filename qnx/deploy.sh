#!/usr/bin/env bash
# Copy the QNX build (build/qnx/bin) plus the target-side scripts to a running
# QNX 8.0 target over ssh/scp.
#
#   qnx/deploy.sh [TARGET_IP]
#   env: QNX_TARGET_IP   target address (default: `mkqnximage --getip` in $QNX_VM_DIR)
#        QNX_VM_DIR      mkqnximage output dir (default ~/qnx-target/sentinel-vm)
#        QNX_USER        ssh user (default root)
#        QNX_TARGET_DIR  install dir on the target (default /data/home/$QNX_USER/sentinel-rt)
#        SSH_OPTS        extra ssh/scp options
set -euo pipefail
cd "$(dirname "$0")/.."

QNX_USER=${QNX_USER:-root}
QNX_VM_DIR=${QNX_VM_DIR:-$HOME/qnx-target/sentinel-vm}
QNX_TARGET_DIR=${QNX_TARGET_DIR:-/data/home/$QNX_USER/sentinel-rt}
IP=${1:-${QNX_TARGET_IP:-}}
if [ -z "$IP" ]; then
    if command -v mkqnximage >/dev/null && [ -d "$QNX_VM_DIR" ]; then
        IP=$(cd "$QNX_VM_DIR" && mkqnximage --getip)
    fi
fi
[ -n "$IP" ] || { echo "usage: qnx/deploy.sh TARGET_IP (or set QNX_TARGET_IP)" >&2; exit 2; }

BIN=build/qnx/bin
[ -x "$BIN/sentinel" ] || { echo "no QNX build: run 'make TARGET=qnx' first" >&2; exit 1; }

# shellcheck disable=SC2086
SSH="ssh ${SSH_OPTS:-} $QNX_USER@$IP"
echo "deploying to $QNX_USER@$IP:$QNX_TARGET_DIR"
$SSH "mkdir -p $QNX_TARGET_DIR/bin $QNX_TARGET_DIR/bench $QNX_TARGET_DIR/scenarios/profiles"
# shellcheck disable=SC2086
scp ${SSH_OPTS:-} "$BIN"/* "$QNX_USER@$IP:$QNX_TARGET_DIR/bin/"
# shellcheck disable=SC2086
scp ${SSH_OPTS:-} bench/run-bench.sh qnx/run-target.sh "$QNX_USER@$IP:$QNX_TARGET_DIR/"
# shellcheck disable=SC2086
scp ${SSH_OPTS:-} scenarios/run.sh scenarios/[0-9]*.sh "$QNX_USER@$IP:$QNX_TARGET_DIR/scenarios/"
# shellcheck disable=SC2086
scp ${SSH_OPTS:-} scenarios/profiles/*.env "$QNX_USER@$IP:$QNX_TARGET_DIR/scenarios/profiles/"
$SSH "chmod +x $QNX_TARGET_DIR/bin/* $QNX_TARGET_DIR/*.sh $QNX_TARGET_DIR/scenarios/run.sh; ls -l $QNX_TARGET_DIR/bin"
echo
echo "on the target:"
echo "  cd $QNX_TARGET_DIR && ./run-target.sh            # start everything"
echo "  ./bin/test_core && ./bin/test_ipc && ./bin/test_integration ./bin"
echo "  ./run-bench.sh ./bin                              # reaction-latency benchmark"
echo "  ./scenarios/run.sh --bin ./bin                    # all fault scenarios, strict profile"
