# Sentinel-RT build (GNU Make).
#
#   make                  host build (gcc) into build/host
#   make test             unit tests + host integration test + dashboard self-test
#   make bench            reaction-latency benchmark on the host
#   make TARGET=qnx       cross-compile for QNX 8.0 x86_64 into build/qnx
#                         (source ~/qnx800/qnxsdp-env.sh first; see qnx/README.md)
#   make qnx-check        NOT a QNX build: gcc -fsyntax-only -D__QNXNTO__ of every
#                         QNX source against stub headers whose prototypes are
#                         transcribed from the QNX 8.0 docs (tools/qnxstub)
#   make clean

TARGET ?= host
WERROR ?= -Werror

ifeq ($(TARGET),qnx)
  # QNX 8.0 qcc page (com.qnx.doc.neutrino.utilities/topic/q/qcc.html):
  #  -Vgcc_ntox86_64  the x86_64 target ("gcc_ntox86_64 (default)")
  #  -std=c11 (in CFLAGS below) hides non-ISO symbols unless _QNX_SOURCE is
  #           defined ("also use the -D option to define _QNX_SOURCE")
  #  -pthread         not needed: qcc ignores it with a warning
  #  -lsocket         sockets live in libsocket.so (io-sock; there is no static
  #                   libsocket.a: qnxsdp.migration/topic/migrate_app.html)
  #  -lm              math is libm ("Library: libm" on sin(), atan2())
  #  Msg*/name_*/dispatch_*/resmgr_*/iofunc_* are "Library: libc" (implicit).
  CC := qcc -Vgcc_ntox86_64
  BUILD := build/qnx
  OS_CPPFLAGS := -D_QNX_SOURCE
  OS_LDLIBS := -lsocket -lm
  THREADS :=
  IPC_SRC := src/common/sipc_qnx.c
  DEV_SRC := src/resmgr/resmgr_qnx.c
  # For qcc, -M means "generate a mapfile" and -MMD/-MP are not listed (the
  # page routes preprocessor options through -Wp, untested here). To keep the
  # first qcc build as plain as possible, the QNX build writes no dependency
  # files: `override` makes GNU make ignore the generic `CPPFLAGS += ... -MMD
  # -MP` line below. After editing a header, rebuild from clean
  # (rm -rf build/qnx; scripts/qnx-deploy.sh always does).
  override CPPFLAGS += $(OS_CPPFLAGS) -Isrc/common -Isrc/sentinel -Isrc/armsim -Isrc/teleop
else ifeq ($(TARGET),host)
  ifeq ($(origin CC),default)
    CC := gcc
  endif
  BUILD := build/host
  OS_CPPFLAGS := -D_GNU_SOURCE
  OS_LDLIBS := -lm
  THREADS := -pthread
  IPC_SRC := src/common/sipc_linux.c
  DEV_SRC := src/resmgr/devshim_linux.c
else
  $(error TARGET must be 'host' or 'qnx', not '$(TARGET)')
endif

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra $(WERROR) $(THREADS)
CPPFLAGS += $(OS_CPPFLAGS) -Isrc/common -Isrc/sentinel -Isrc/armsim -Isrc/teleop -MMD -MP
LDFLAGS += $(THREADS)
LDLIBS += $(OS_LDLIBS)

OBJ := $(BUILD)/obj
BIN := $(BUILD)/bin

# shared by every program: utilities, kinematics, IPC layer, rules, control client
LIB_SRC := src/common/srt_util.c src/common/arm_model.c $(IPC_SRC) \
           src/sentinel/sentinel_core.c src/sentinel/ctl_client.c
LIB_OBJ := $(patsubst %.c,$(OBJ)/%.o,$(LIB_SRC))

SENTINEL_OBJ := $(patsubst %.c,$(OBJ)/%.o,src/sentinel/sentinel_main.c src/sentinel/telemetry.c)
CTL_OBJ      := $(patsubst %.c,$(OBJ)/%.o,src/sentinel/sentinelctl.c)
ARMSIM_OBJ   := $(patsubst %.c,$(OBJ)/%.o,src/armsim/armsim.c src/armsim/arm_dyn.c)
TELEOP_OBJ   := $(patsubst %.c,$(OBJ)/%.o,src/teleop/teleop.c src/teleop/trajectory.c)
FAULTINJ_OBJ := $(patsubst %.c,$(OBJ)/%.o,src/faultinj/faultinj.c)
DEV_OBJ      := $(patsubst %.c,$(OBJ)/%.o,$(DEV_SRC))
BENCH_OBJ    := $(patsubst %.c,$(OBJ)/%.o,bench/latbench.c)

T_CORE_OBJ  := $(patsubst %.c,$(OBJ)/%.o,tests/test_core.c)
T_IPC_OBJ   := $(patsubst %.c,$(OBJ)/%.o,tests/test_ipc.c)
T_KIN_OBJ   := $(patsubst %.c,$(OBJ)/%.o,tests/test_kin.c src/teleop/trajectory.c)
T_ARM_OBJ   := $(patsubst %.c,$(OBJ)/%.o,tests/test_arm.c src/armsim/arm_dyn.c)
T_INTEG_OBJ := $(patsubst %.c,$(OBJ)/%.o,tests/test_integration.c)
T_TEL_OBJ   := $(patsubst %.c,$(OBJ)/%.o,tests/test_tel.c src/sentinel/telemetry.c)

PROGS := sentinel sentinelctl armsim teleop faultinj sentinel-dev latbench
TESTS := test_core test_ipc test_kin test_arm test_tel test_integration
ALL_OBJ := $(LIB_OBJ) $(SENTINEL_OBJ) $(CTL_OBJ) $(ARMSIM_OBJ) $(TELEOP_OBJ) $(FAULTINJ_OBJ) \
           $(DEV_OBJ) $(BENCH_OBJ) $(T_CORE_OBJ) $(T_IPC_OBJ) $(T_KIN_OBJ) $(T_ARM_OBJ) \
           $(T_INTEG_OBJ) $(T_TEL_OBJ)

.PHONY: all clean test unit integration bench qnx-check viz qnx-fill-test

all: $(addprefix $(BIN)/,$(PROGS) $(TESTS))

$(OBJ)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

LINK = @mkdir -p $(@D) && echo "  LINK $@" && $(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/sentinel: $(SENTINEL_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/sentinelctl: $(CTL_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/armsim: $(ARMSIM_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/teleop: $(TELEOP_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/faultinj: $(FAULTINJ_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/sentinel-dev: $(DEV_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/latbench: $(BENCH_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/test_core: $(T_CORE_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/test_ipc: $(T_IPC_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/test_kin: $(T_KIN_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/test_arm: $(T_ARM_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/test_integration: $(T_INTEG_OBJ) $(LIB_OBJ)
	$(LINK)
$(BIN)/test_tel: $(T_TEL_OBJ) $(LIB_OBJ)
	$(LINK)

ifeq ($(TARGET),qnx)
test unit integration bench viz qnx-fill-test:
	@echo "QNX binaries cannot run on the build host. Deploy with qnx/deploy.sh and run"
	@echo "the tests on the target (see qnx/README.md)."
	@exit 1
else
unit: all
	$(BIN)/test_core
	$(BIN)/test_ipc
	$(BIN)/test_kin
	$(BIN)/test_arm
	$(BIN)/test_tel
	$(BIN)/test_tel --dump | python3 -c 'import json,sys; n=sum(1 for l in sys.stdin if json.loads(l)); print("test_tel: %d dumped lines parse as JSON" % n)'

integration: all
	$(BIN)/test_integration $(BIN)

test: unit integration viz qnx-fill-test

# scripts/qnx-fill-docs.py against a FAKE capture, on a temp copy of the docs
qnx-fill-test:
	tests/test_qnx_fill.sh

# dashboard: server self-test (no browser), then the page in headless Chrome
# (tests/test_viz_ui.sh skips itself when no Chrome/Chromium is installed)
viz:
	python3 host/viz/viz.py --selftest
	tests/test_viz_ui.sh

bench: all
	bench/run-bench.sh $(BIN)
endif

# Syntax/type check of the QNX build's sources on a machine without the SDP.
# Catches signature mismatches against the documented QNX 8.0 prototypes;
# says nothing about the real headers' layouts, link errors or behaviour.
QNX_CHECK_SRC := src/common/srt_util.c src/common/arm_model.c src/common/sipc_qnx.c \
                 src/sentinel/sentinel_core.c src/sentinel/ctl_client.c \
                 src/sentinel/sentinel_main.c src/sentinel/telemetry.c src/sentinel/sentinelctl.c \
                 src/armsim/armsim.c src/armsim/arm_dyn.c src/teleop/teleop.c \
                 src/teleop/trajectory.c src/faultinj/faultinj.c src/resmgr/resmgr_qnx.c \
                 bench/latbench.c $(wildcard tests/test_*.c) \
                 docs/codelab/minimal/watchdog.c docs/codelab/minimal/heartbeat.c
# Same -std/-W/-D_QNX_SOURCE as TARGET=qnx. The libc headers underneath the
# stubs are glibc's, which ignore _QNX_SOURCE, so POSIX/XSI + glibc's default
# (BSD/SVID: usleep) set is requested explicitly; NOT -D_GNU_SOURCE, which
# would hide uses of GNU-only extensions that QNX's libc lacks.
QNX_CHECK_CPPFLAGS := -D__QNXNTO__ -D__QNX__ -D_QNX_SOURCE -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE \
                      -Itools/qnxstub -Isrc/common -Isrc/sentinel -Isrc/armsim -Isrc/teleop
qnx-check:
	@for f in $(QNX_CHECK_SRC); do \
	  gcc -fsyntax-only -std=c11 -Wall -Wextra -Werror $(QNX_CHECK_CPPFLAGS) $$f || exit 1; \
	done; echo "qnx-check: $(words $(QNX_CHECK_SRC)) files OK against the QNX 8.0 stub headers (not a qcc build)"

clean:
	rm -rf build/host build/qnx

-include $(patsubst %.o,%.d,$(ALL_OBJ))
