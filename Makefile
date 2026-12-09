.DEFAULT_GOAL := help

PIO := $(if $(wildcard .venv/bin/pio),.venv/bin/pio,pio)
CLANG_TIDY := $(or $(shell command -v clang-tidy 2>/dev/null),/opt/homebrew/opt/llvm/bin/clang-tidy)
FW_ENV ?= x4pro
SIM_ENV ?= simulator_x4_pro
BACKUP_DIR ?= $(HOME)/x4pro-backups
BACKUP_BAUD ?= 115200

.PHONY: help sim build-sim sim-reset build flash monitor flash-monitor backup \
	verify verify-all format format-changed cppcheck compiledb tidy \
	clean sync-upstream

help: ## Show available make commands
	@awk 'BEGIN {FS = ":.*## "; printf "\nUsage:\n  make <target>\n\nTargets:\n"} /^[a-zA-Z0-9_-]+:.*## / {printf "  %-16s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@printf "\nVariables (override with VAR=value):\n"
	@printf "  %-16s %s\n" "FW_ENV" "$(FW_ENV)"
	@printf "  %-16s %s\n" "SIM_ENV" "$(SIM_ENV)"
	@printf "  %-16s %s\n" "FILES" "(optional for 'make tidy', e.g. FILES=src/main.cpp)"
	@printf "  %-16s %s\n" "PORT" "(optional for 'make backup', auto-detected if unique)"
	@printf "  %-16s %s\n" "BACKUP_FILE" "(optional for 'make backup', default: $(BACKUP_DIR)/x4pro_backup_<timestamp>.bin)"
	@printf "  %-16s %s\n" "BACKUP_BAUD" "$(BACKUP_BAUD) (for 'make backup')"

sim: ## Build and launch the macOS X4 Pro simulator
	$(PIO) run -e $(SIM_ENV) -t run_simulator

build-sim: ## Build the macOS X4 Pro simulator without launching
	$(PIO) run -e $(SIM_ENV)

sim-reset: ## Clear simulated SD card cache (fs_/.crosspoint)
	rm -rf fs_/.crosspoint

build: ## Build the Xteink X4 Pro firmware
	$(PIO) run -e $(FW_ENV)

flash: ## Build and flash X4 Pro firmware over USB-C
	$(PIO) run -e $(FW_ENV) -t upload

monitor: ## Open serial monitor for a connected X4 Pro
	$(PIO) device monitor

flash-monitor: ## Flash X4 Pro firmware and open serial monitor
	$(PIO) run -e $(FW_ENV) -t upload -t monitor

backup: ## Back up full 16MB X4 Pro SPI flash over USB-C (read-only)
	@set -eu; \
	PORT_DEV="$(PORT)"; \
	if [ -z "$$PORT_DEV" ]; then \
		set -- /dev/cu.usbmodem* /dev/ttyACM*; \
		FOUND=""; COUNT=0; \
		for p in "$$@"; do \
			if [ -e "$$p" ]; then \
				FOUND="$$FOUND $$p"; \
				COUNT=$$((COUNT + 1)); \
			fi; \
		done; \
		if [ "$$COUNT" -eq 0 ]; then \
			echo "Error: no X4 Pro USB serial port found (/dev/cu.usbmodem* or /dev/ttyACM*)." >&2; \
			echo "Wake/connect the device (or hold Left/GPIO0 while resetting), or pass PORT=..." >&2; \
			exit 1; \
		elif [ "$$COUNT" -gt 1 ]; then \
			echo "Error: multiple serial ports found:$$FOUND" >&2; \
			echo "Pass PORT=/dev/... explicitly." >&2; \
			exit 1; \
		fi; \
		PORT_DEV=$${FOUND# }; \
	fi; \
	OUT="$(BACKUP_FILE)"; \
	if [ -z "$$OUT" ]; then \
		OUT="$(BACKUP_DIR)/x4pro_backup_$$(date +%Y%m%d_%H%M%S).bin"; \
	fi; \
	if [ -e "$$OUT" ]; then \
		echo "Error: refusing to overwrite existing file: $$OUT" >&2; \
		exit 1; \
	fi; \
	mkdir -p "$$(dirname "$$OUT")"; \
	TMP="$$OUT.part"; \
	trap 'rm -f "$$TMP"' EXIT INT TERM; \
	echo "Backing up 16MB X4 Pro flash from $$PORT_DEV at $(BACKUP_BAUD) baud -> $$OUT"; \
	"$(PIO)" pkg exec -p tool-esptoolpy -- esptool.py --chip esp32s3 -p "$$PORT_DEV" -b "$(BACKUP_BAUD)" read-flash 0x0 0x1000000 "$$TMP"; \
	SIZE=$$(wc -c < "$$TMP" | tr -d ' '); \
	if [ "$$SIZE" != "16777216" ]; then \
		echo "Error: expected 16777216 bytes, got $$SIZE bytes." >&2; \
		exit 1; \
	fi; \
	mv "$$TMP" "$$OUT"; \
	trap - EXIT INT TERM; \
	echo "Backup complete: $$OUT ($$SIZE bytes)"; \
	if command -v shasum >/dev/null 2>&1; then \
		shasum -a 256 "$$OUT"; \
	elif command -v sha256sum >/dev/null 2>&1; then \
		sha256sum "$$OUT"; \
	fi; \
	echo "To restore later:"; \
	echo "  $(PIO) pkg exec -p tool-esptoolpy -- esptool.py --chip esp32s3 -p $$PORT_DEV -b $(BACKUP_BAUD) write-flash 0x0 \"$$OUT\""

verify: ## Run format check, cppcheck, clang-tidy (changed src/), and dual builds
	./bin/verify

verify-all: ## Run full verification including clang-tidy across all src/ files
	./bin/verify --all

format: ## Auto-format all tracked C/C++ files
	./bin/clang-format-fix

format-changed: ## Auto-format only modified C/C++ files
	./bin/clang-format-fix -g

cppcheck: ## Run cppcheck static analysis on FW_ENV (default: x4pro)
	$(PIO) check -e $(FW_ENV) --fail-on-defect low --fail-on-defect medium --fail-on-defect high

compiledb: ## Generate compile_commands.json from SIM_ENV (default: simulator_x4_pro)
	$(PIO) run -e $(SIM_ENV) -t compiledb

tidy: compiledb ## Run clang-tidy on FILES=... or changed src/ C++ files
	@if [ -n "$(FILES)" ]; then \
		"$(CLANG_TIDY)" --warnings-as-errors='*' -p . $(FILES); \
	else \
		TIDY_FILES=$$( { git diff --name-only --diff-filter=ACMRTUXB HEAD -- src 2>/dev/null || true; git ls-files --others --exclude-standard -- src; } \
			| grep -E '\.(cpp|cc|cxx|c)$$' | sort -u \
			| python3 -c 'import json, sys; compiled = {e.get("file", "") for e in json.load(open("compile_commands.json", encoding="utf-8"))}; print("\n".join(p.strip() for p in sys.stdin if p.strip() in compiled))' || true ); \
		if [ -z "$$TIDY_FILES" ]; then \
			echo "No modified src/ C++ files in simulator compile_commands.json; pass FILES=src/path.cpp or run 'make verify-all'."; \
		else \
			echo "$$TIDY_FILES" | xargs "$(CLANG_TIDY)" --warnings-as-errors='*' -p .; \
		fi; \
	fi

clean: ## Clean PlatformIO build artifacts for FW_ENV and SIM_ENV
	$(PIO) run -e $(FW_ENV) -t clean
	$(PIO) run -e $(SIM_ENV) -t clean

sync-upstream: ## Fetch upstream (crosspoint-reader) and show branch divergence
	git fetch upstream --prune
	git status -sb
	@echo "Commits ahead/behind upstream/develop:"
	@git rev-list --left-right --count HEAD...upstream/develop | awk '{printf "  ahead: %s  behind: %s\n", $$1, $$2}'
