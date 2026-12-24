set shell := ["sh", "-cu"]
set windows-shell := ["powershell.exe", "-NoLogo", "-Command"]

PYTHON := if os() == "windows" { "python" } else { "python3" }

list:
    @cmake --list-presets=all

config generator preset="debug":
    @{{PYTHON}} Tools/Scripts/build.py config {{generator}} {{preset}}

switch preset:
    @{{PYTHON}} Tools/Scripts/build.py switch {{preset}}

build target="all":
    @{{PYTHON}} Tools/Scripts/build.py build --target {{target}}

run target="all" *args="":
    @{{PYTHON}} Tools/Scripts/build.py run --target {{target}} -- {{args}}

[unix]
[positional-arguments]
test *args:
    @{{PYTHON}} Tools/Scripts/build.py test "$@"

[windows]
[script("python")]
test *args:
    import subprocess, sys
    sys.exit(subprocess.call([sys.executable, "Tools/Scripts/build.py", "test", *sys.argv[1:]]))

format:
    @{{PYTHON}} Tools/Scripts/build.py format

format-check:
    @{{PYTHON}} Tools/Scripts/build.py format --check

headers *args="":
    @{{PYTHON}} Tools/Scripts/headers.py {{args}}

headers-check:
    @{{PYTHON}} Tools/Scripts/headers.py --check

lint *args="":
    @{{PYTHON}} Tools/Scripts/lint.py {{args}}

install prefix="":
    @{{PYTHON}} Tools/Scripts/build.py install --prefix "{{prefix}}"

uninstall prefix="":
    @{{PYTHON}} Tools/Scripts/build.py uninstall --prefix "{{prefix}}"

[confirm("This will clean all build products! (y/n)")]
clean:
    @{{PYTHON}} Tools/Scripts/build.py run --target clean
