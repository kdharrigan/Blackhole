# Convenience targets for Unix shells.  On Windows (or anywhere without make)
# use the equivalent cross-platform runner instead:
#     py run.py all-checks
#
# Everything here runs on a workstation; the firmware is built with `pio run`.

PY ?= python3

.PHONY: help bake assets check test compare preview syntax host clean

help:
	@echo "make bake      re-trace the geodesics and rebuild assets/*.bin (~65 s)"
	@echo "make assets    regenerate src/bh_assets_data.cpp from assets/*.bin"
	@echo "make test      integrator vs closed-form Schwarzschild"
	@echo "make compare   firmware C vs preview.py, bit for bit"
	@echo "make check     the offline acceptance criteria"
	@echo "make syntax    type-check the Arduino-dependent sources"
	@echo "make preview   render a frame from the baked LUTs"
	@echo "make all-checks  test + compare + check + syntax"

bake:
	$(PY) tools/generate_lut.py

assets:
	$(PY) tools/bin2header.py

test:
	$(PY) tools/test_physics.py

compare:
	$(PY) tools/compare_host.py

check:
	$(PY) tools/check_acceptance.py

syntax:
	$(PY) test/syntax_check.py

preview:
	$(PY) tools/preview.py --out bh_preview_lut.png

all-checks: test compare check syntax

clean:
	rm -rf build_host src/bh_assets_data.cpp
