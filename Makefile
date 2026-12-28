PY ?= python3
NATIVE := native/prism

.PHONY: all test examples gallery clean native native-check shots tui-page home install

all: test examples gallery

# --------------------------------------------------------------- Python v1
test:
	$(PY) -m unittest discover -s tests -v

examples:
	@for f in examples/0*.prism; do echo "== $$f"; $(PY) -m prism run $$f -q; done

gallery: examples
	$(PY) tools/build_gallery.py

check:
	@for f in examples/0*.prism; do $(PY) -m prism check $$f; done

# ------------------------------------------------------------- native C99
native:
	$(MAKE) -C native

native-check: native
	@sh native/check.sh

# Regenerate the TUI screenshots from the real UI and rebuild tui.html.
shots: native
	@sh tools/tui_shots.sh

tui-page: shots
	$(PY) tools/build_tui_page.py

# The one-page tour, built from the native binary's own output and renders.
home: native
	$(PY) tools/build_home.py

# One-command setup for a checkout: build, smoke-test, put `prism` on PATH.
# On Termux this is the whole install:  bash install.sh
install:
	bash install.sh

clean:
	rm -f out/*.png gallery.html tui.html index.html shots/*.png
	$(MAKE) -C native clean
