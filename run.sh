#!/usr/bin/env bash

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$ROOT_DIR/build"
INSTALL_DIR="$BUILD_DIR/install"
BIN_DIR="$INSTALL_DIR/bin"
LIB_DIR="$INSTALL_DIR/lib"
RUNCONTROL_PORT="${RUNCONTROL_PORT:-44000}"
LAUNCH_LOG_DIR="${LAUNCH_LOG_DIR:-$BUILD_DIR/logs/launch_$(date +%Y%m%d_%H%M%S)}"

die() {
  echo "ERROR: $*" >&2
  exit 1
}

for executable in euRun euCliProducer euCliCollector; do
  [[ -x "$BIN_DIR/$executable" ]] ||
    die "Missing $BIN_DIR/$executable. Run ./install.sh first."
done
[[ -f "$LIB_DIR/libeudaq_module_calvision.so" ]] ||
  die "Missing Calvision module. Run ./install.sh first."

for process in euCliProducer euCliCollector euRun; do
  pkill -x "$process" 2>/dev/null || true
done

for process in euCliProducer euCliCollector euRun; do
  for _ in $(seq 1 20); do
    pgrep -x "$process" >/dev/null 2>&1 || break
    sleep 0.25
  done
  pgrep -x "$process" >/dev/null 2>&1 &&
    die "Timed out waiting for $process to exit"
done

mkdir -p "$LAUNCH_LOG_DIR" "$BUILD_DIR/state"

export CODAQ_ROOT="$ROOT_DIR"
export CODAQ_CONFIG_DIR="$ROOT_DIR/config"
export CODAQ_STATE_DIR="$BUILD_DIR/state"
export EUDAQ_MODULE_DIR="$LIB_DIR"
export EUDAQ_MODULE_IGNORE_DEFALUT=1
export LD_LIBRARY_PATH="$LIB_DIR${CAEN_LIB_DIR:+:$CAEN_LIB_DIR}${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export LAUNCH_LOG_DIR

if [[ -n "${DISPLAY:-}" && -z "${QT_XCB_GL_INTEGRATION:-}" ]]; then
  export QT_XCB_GL_INTEGRATION=none
fi

cd "$ROOT_DIR"

"$BIN_DIR/euRun" >> "$LAUNCH_LOG_DIR/euRun.log" 2>&1 &
runcontrol_pid=$!
sleep 1
kill -0 "$runcontrol_pid" 2>/dev/null ||
  die "euRun exited immediately; see $LAUNCH_LOG_DIR/euRun.log"

ready=0
for _ in $(seq 1 120); do
  if ss -ltn 2>/dev/null |
     awk -v port=":$RUNCONTROL_PORT" '$4 ~ port "$" {found=1} END{exit !found}'; then
    ready=1
    break
  fi
  sleep 0.25
done
(( ready == 1 )) ||
  die "euRun did not open tcp://localhost:$RUNCONTROL_PORT"

"$BIN_DIR/euCliCollector" -n FERSDataCollector -t my_dc0 \
  >> "$LAUNCH_LOG_DIR/my_dc0.log" 2>&1 &

echo "coDAQ launched."
echo "Logs: $LAUNCH_LOG_DIR"
echo "Use Devices, FERS, and DRS tabs, then click Init and Config."

