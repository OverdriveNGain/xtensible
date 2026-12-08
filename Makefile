.DEFAULT_GOAL := help

PIO := $(if $(wildcard .venv/bin/pio),.venv/bin/pio,pio)
CLANG_TIDY := $(or $(shell command -v clang-tidy 2>/dev/null),/opt/homebrew/opt/llvm/bin/clang-tidy)
FW_ENV ?= x4pro
SIM_ENV ?= simulator_x4_pro

.PHONY: help sim build-sim sim-reset build flash monitor flash-monitor \
	verify verify-all format format-changed cppcheck compiledb tidy \
	clean sync-upstream

help: ## Show available make commands
	@awk 'BEGIN {FS = ":.*## "; printf "\nUsage:\n  make <target>\n\nTargets:\n"} /^[a-zA-Z0-9_-]+:.*## / {printf "  %-16s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@printf "\nVariables (override with VAR=value):\n"
	@printf "  %-16s %s\n" "FW_ENV" "$(FW_ENV)"
	@printf "  %-16s %s\n" "SIM_ENV" "$(SIM_ENV)"
	@printf "  %-16s %s\n" "FILES" "(optional for 'make tidy', e.g. FILES=src/main.cpp)"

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
