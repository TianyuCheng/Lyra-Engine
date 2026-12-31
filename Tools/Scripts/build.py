import os
import sys
import json
import shlex
import shutil
import argparse
import subprocess
from pathlib import Path
from copy import deepcopy
from contextlib import contextmanager
from dataclasses import dataclass, asdict

PROJECT_ROOT = Path(__file__).resolve().parents[2]
BUILD_DIR = PROJECT_ROOT / "Scratch"

def ensure_windows_msvc_env():
    if sys.platform != "win32":
        return
    if shutil.which("cl.exe"):
        return
    vswhere = os.path.expandvars(r"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe")
    if not os.path.exists(vswhere):
        print(">>> Warning: Visual Studio Installer (vswhere.exe) not found. Cannot locate MSVC environment.")
        return
    try:
        proc = subprocess.run([vswhere, "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True)
        vs_path = proc.stdout.strip()
        if not vs_path:
            print(">>> Warning: No Visual Studio installation found. Please install Visual Studio with 'Desktop development with C++'.")
            return
        vcvars = os.path.join(vs_path, "VC", "Auxiliary", "Build", "vcvars64.bat")
        if not os.path.exists(vcvars):
            print(f">>> Warning: MSVC x64 toolset not found at '{vcvars}'. Ensure the 'MSVC v143 - VS 2022 C++ x64/x86 build tools' component is installed.")
            return
        proc = subprocess.run(["cmd.exe", "/c", vcvars, "&", "set"], capture_output=True, text=True, check=True)
        for line in proc.stdout.splitlines():
            if "=" in line and not line.startswith("="):
                k, v = line.split("=", 1)
                os.environ[k] = v
        print(f">>> Initialized MSVC environment from: {vs_path}")
    except Exception as e:
        print(f">>> Warning: Failed to initialize MSVC environment: {e}")

# This is the project that editor/player will load by default.
LYRA_DEFAULT_PROJECT = BUILD_DIR / "project"
os.makedirs(LYRA_DEFAULT_PROJECT, exist_ok=True)
os.environ["LYRA_DEFAULT_PROJECT"] = str(LYRA_DEFAULT_PROJECT)

@dataclass
class BuildConfig:
    generator: str
    preset: str

@contextmanager
def config_file(mode):
    build_root = BUILD_DIR
    os.makedirs(build_root, exist_ok=True)
    filename = build_root / "config.json"

    # make sure the config file exists
    if mode == "r":
        if not os.path.exists(filename):
            with open(filename, "w") as f:
                print("{}", file=f)

    # open the file in requested mode
    with open(filename, mode) as f:
        yield f

def load_config():
    with config_file("r") as f:
        data = json.load(f)
        return BuildConfig(**data)

def save_config(config: BuildConfig):
    with config_file("w") as f:
        json.dump(asdict(config), f, indent=2)

def execute(args, env_vars={}, **kwargs):
    print(f">>> {shlex.join(args)}")
    environ = deepcopy(os.environ)
    environ.update(env_vars)
    if "env" not in kwargs:
        kwargs["env"] = environ
    proc = subprocess.run(args, **kwargs)
    return proc

def do_config(args: argparse.Namespace):
    config = BuildConfig(generator=args.generator, preset=args.preset)
    save_config(config)
    command = ["cmake", "--preset", config.generator]
    execute(command, check=True)
    print(f">>> Project configuration complete!")
    print(f">>> {config}")

def do_switch(args: argparse.Namespace):
    config = load_config()
    config.preset = args.preset
    save_config(config)
    print(f">>> Project configuration updated!")
    print(f">>> {config}")

def do_build(args: argparse.Namespace):
    config = load_config()
    preset = f"{config.generator}-{config.preset}"
    command = ["cmake", "--build", "--preset", preset]
    if args.target and args.target != "all":
        if args.target == "lyra" or args.target.startswith("lyra-"):
            target = args.target
        else:
            target = f"lyra-{args.target}"
        command.extend(["--target", target])
    execute(command, check=True)

def resolve_cli_path_args(cli_args: list[str], base_dir: Path) -> list[str]:
    resolved = []
    i = 0
    while i < len(cli_args):
        tok = cli_args[i]
        if tok in ("-p", "--project") and i + 1 < len(cli_args):
            p = Path(cli_args[i + 1])
            if not p.is_absolute():
                p = (base_dir / p).resolve()
            resolved.extend([tok, str(p)])
            i += 2
        elif tok.startswith("--project="):
            raw = tok.split("=", 1)[1]
            p = Path(raw)
            if not p.is_absolute():
                p = (base_dir / p).resolve()
            resolved.append(f"--project={p}")
            i += 1
        else:
            resolved.append(tok)
            i += 1
    return resolved

def do_run(args: argparse.Namespace):
    cli_subcommands = {
        "editor": "edit",
        "lyra-editor": "edit",
        "player": "play",
        "lyra-player": "play",
    }
    subcmd = cli_subcommands.get(args.target)
    if subcmd or args.target == "lyra":
        build_args = argparse.Namespace(target="lyra")
        show_target = "show-lyra"
    else:
        build_args = args
        show_target = f"show-{args.target}"

    do_build(build_args)
    config = load_config()
    preset = f"{config.generator}-{config.preset}"
    command = ["cmake", "--build", "--preset", preset, "--target", show_target]
    proc = execute(command, check=True, text=True, capture_output=True)
    info = proc.stdout.strip().splitlines()
    directory = info[-2].strip()
    executable = info[-1].strip()
    executable = os.path.join(directory, executable)

    forwarded_args = resolve_cli_path_args(args.args, Path.cwd())
    if subcmd:
        command = [executable, subcmd] + forwarded_args
    else:
        command = [executable] + forwarded_args
    print(">>> EXE:", executable)

    # run from BUILD_DIR to avoid cluttering project root
    execute(command, cwd=str(BUILD_DIR), check=True)

def default_install_prefix() -> Path:
    if sys.platform == "win32":
        local_app_data = os.environ.get("LOCALAPPDATA")
        base = Path(local_app_data) if local_app_data else (Path.home() / "AppData" / "Local")
        return base / "Lyra-Engine"
    return Path.home() / ".local"

def install_info_file() -> Path:
    return BUILD_DIR / "install_info.json"

def config_name_from_preset(preset: str) -> str:
    mapping = {
        "debug": "Debug",
        "release": "Release",
        "relwithdebinfo": "RelWithDebInfo",
        "minsizerel": "MinSizeRel",
    }
    return mapping.get(preset.lower(), preset)

def sdk_install_targets() -> list[str]:
    targets = [
        "lyra-engine",
        "lyra-bindgen",
        "lyra",
        "lyra-player",
        "lyra-editor",
        "lyra-slang",
        "lyra-glfw",
        "lyra-softgpu",
        "lyra-vulkan",
        "lyra-forward",
        "lyra-deferred",
        "lyra-pathtracer",
    ]
    if sys.platform == "darwin":
        targets.append("lyra-metal")
    elif sys.platform == "win32":
        targets.append("lyra-d3d12")
    return targets

def do_install(args: argparse.Namespace):
    config = load_config()
    build_dir = BUILD_DIR / config.generator
    cmake_config = config_name_from_preset(config.preset)
    prefix = Path(args.prefix).expanduser().resolve() if args.prefix else default_install_prefix()

    # Build only SDK targets (skip unit tests and RHI tests) unless --no-build is set
    if not getattr(args, "no_build", False):
        preset = f"{config.generator}-{config.preset}"
        targets = sdk_install_targets()
        cmd_build = ["cmake", "--build", "--preset", preset, "--target"] + targets
        proc = execute(cmd_build)
        if proc.returncode != 0:
            sys.exit(proc.returncode)

    cmd = ["cmake", "--install", str(build_dir), "--config", cmake_config, "--prefix", str(prefix)]
    proc = execute(cmd)
    if proc.returncode != 0:
        sys.exit(proc.returncode)

    # Persist install manifest for reliable cross-platform uninstall
    manifest_src = build_dir / "install_manifest.txt"
    manifest_dir = prefix / "share" / "Lyra-Engine"
    manifest_dst = manifest_dir / "install_manifest.txt"
    if manifest_src.exists():
        manifest_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(manifest_src, manifest_dst)
        print(f">>> Saved install manifest to: {manifest_dst}")

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    with open(install_info_file(), "w") as f:
        json.dump({
            "prefix": str(prefix),
            "config": cmake_config,
            "generator": config.generator,
            "manifest": str(manifest_dst),
        }, f, indent=2)

    print(f">>> Lyra-Engine installed successfully to: {prefix}")

def do_uninstall(args: argparse.Namespace):
    prefix = None
    manifest_path = None

    if args.prefix:
        prefix = Path(args.prefix).expanduser().resolve()
        manifest_path = prefix / "share" / "Lyra-Engine" / "install_manifest.txt"
    elif install_info_file().exists():
        with open(install_info_file(), "r") as f:
            info = json.load(f)
        prefix = Path(info["prefix"])
        manifest_path = Path(info["manifest"])
    else:
        prefix = default_install_prefix()
        manifest_path = prefix / "share" / "Lyra-Engine" / "install_manifest.txt"

    removed_files = 0
    candidate_dirs = set()

    if manifest_path and manifest_path.exists():
        with open(manifest_path, "r") as f:
            lines = [line.strip() for line in f if line.strip()]
        for entry in lines:
            p = Path(entry)
            if p.is_file() or p.is_symlink():
                p.unlink()
                removed_files += 1
                candidate_dirs.add(p.parent)
            elif p.exists():
                candidate_dirs.add(p)
        manifest_path.unlink(missing_ok=True)
        candidate_dirs.add(manifest_path.parent)
    else:
        print(f">>> Warning: install manifest not found at {manifest_path}")

    # Remove macOS Framework bundle assembled by InstallMacOSFramework.cmake
    if sys.platform == "darwin" and prefix:
        fw_dir = prefix / "Frameworks" / "Lyra.framework"
        if fw_dir.exists():
            shutil.rmtree(fw_dir)
            print(f">>> Removed framework bundle: {fw_dir}")
            candidate_dirs.add(fw_dir.parent)

    # Prune empty directories created by install, stopping strictly below prefix
    if prefix:
        for d in sorted(candidate_dirs, key=lambda x: len(x.parts), reverse=True):
            curr = d
            while curr != prefix and curr != curr.parent:
                try:
                    if curr.exists() and curr.is_dir() and not any(curr.iterdir()):
                        curr.rmdir()
                    else:
                        break
                except OSError:
                    break
                curr = curr.parent

    if install_info_file().exists():
        install_info_file().unlink(missing_ok=True)

    print(f">>> Uninstalled {removed_files} file(s) from {prefix}")

def do_test(args: argparse.Namespace):
    config = load_config()
    preset = f"{config.generator}-{config.preset}"

    # Handle extra positional/flag args
    extra_args = getattr(args, "extra_args", [])
    for extra in extra_args:
        if extra == "--headless":
            args.headless = True
        elif extra == "--include-long":
            args.include_long = True
        elif not extra.startswith("-") and args.target in ("all", None):
            args.target = extra

    if not args.target:
        args.target = "all"
    elif args.target == "--headless":
        args.headless = True
        args.target = "all"
    elif args.target == "--include-long":
        args.include_long = True
        args.target = "all"

    target = args.target if args.target in ("unit-tests", "editor-tests", "rhi-tests", "testkit") else "testkit"
    command = ["cmake", "--build", "--preset", preset, "--target", target]
    env_vars = {}
    if args.target and args.target not in ("all", "unit-tests", "editor-tests", "rhi-tests", "testkit"):
        env_vars["LYRA_TESTKIT_FILTER"] = args.target
    if args.pattern:
        env_vars["LYRA_TESTKIT_PATTERN"] = args.pattern
    if args.exclude:
        env_vars["LYRA_TESTKIT_EXCLUDE"] = args.exclude
    if getattr(args, "headless", False):
        env_vars["LYRA_TESTKIT_HEADLESS"] = "1"
    if getattr(args, "include_long", False):
        env_vars["LYRA_TESTKIT_INCLUDE_LONG"] = "1"
    execute(command, env_vars, check=True)

def do_amalgamate(args: argparse.Namespace):
    script_path = PROJECT_ROOT / "Tools" / "Scripts" / "headers.py"
    cmd = [sys.executable, str(script_path)]
    if args.check:
        cmd.append("--check")
    execute(cmd, check=True)

def do_format(args: argparse.Namespace):
    import shutil

    clang_format = shutil.which("clang-format")
    if not clang_format:
        print(">>> Error: 'clang-format' executable not found in PATH.")
        sys.exit(1)

    try:
        res = subprocess.check_output(
            ["git", "ls-files", "--", "*.h", "*.hpp", "*.c", "*.cpp", "*.inl"],
            cwd=PROJECT_ROOT,
            text=True,
        )
        all_files = [f for f in res.splitlines() if f.strip()]
    except Exception:
        # Fallback to filesystem scan if git is not available
        extensions = {".h", ".hpp", ".c", ".cpp", ".inl"}
        all_files = [
            str(p.relative_to(PROJECT_ROOT))
            for p in PROJECT_ROOT.rglob("*")
            if p.suffix in extensions
        ]

    exclude_dirs = {"ThirdParty", "Vendors", "external", "_deps", "Scratch", "build"}
    exclude_files: set = set()
    target_files = [
        str(PROJECT_ROOT / f)
        for f in all_files
        if (PROJECT_ROOT / f).exists()
        and not any(part in exclude_dirs or part.startswith("cmake-build-") for part in Path(f).parts)
        and Path(f).name not in exclude_files
    ]

    if not target_files:
        print(">>> No files found to format.")
        return

    base_cmd = [clang_format]
    if args.check:
        base_cmd += ["--dry-run", "--Werror"]
    else:
        base_cmd.append("-i")

    # Run clang-format in batches to avoid command line length limits
    batch_size = 50
    total = len(target_files)
    print(f">>> Formatting {total} files using {clang_format}...")

    for i in range(0, total, batch_size):
        batch = target_files[i:i + batch_size]
        cmd = base_cmd + batch
        proc = subprocess.run(cmd)
        if proc.returncode != 0:
            print(f">>> clang-format failed with exit code {proc.returncode}")
            sys.exit(proc.returncode)

    print(">>> Formatting complete.")

def parse_args():
    parser = argparse.ArgumentParser("Lyra Build Helper")
    subparsers = parser.add_subparsers(dest="mode")

    # just config preset
    config_parser = subparsers.add_parser("config")
    config_parser.add_argument("generator")
    config_parser.add_argument("preset")

    # just switch mode
    switch_parser = subparsers.add_parser("switch")
    switch_parser.add_argument("preset")

    # just build target
    build_parser = subparsers.add_parser("build")
    build_parser.add_argument("--target", default=None)

    # just run target
    test_parser = subparsers.add_parser("run")
    test_parser.add_argument("--target")
    test_parser.add_argument("args", nargs="*")

    # just test target
    test_parser = subparsers.add_parser("test")
    test_parser.add_argument("--target", nargs="?", default="all")
    test_parser.add_argument("--pattern", metavar="REGEX", help="include only RHI test names matching a regular expression")
    test_parser.add_argument("--exclude", metavar="REGEX", help="exclude RHI test names matching a regular expression")
    test_parser.add_argument("--headless", action="store_true", default=False)
    test_parser.add_argument("--include-long", action="store_true", default=False)
    test_parser.add_argument("extra_args", nargs="*")

    # just amalgamate headers
    amalgamate_parser = subparsers.add_parser("amalgamate")
    amalgamate_parser.add_argument("--check", action="store_true", default=False)

    # just headers
    headers_parser = subparsers.add_parser("headers")
    headers_parser.add_argument("--check", action="store_true", default=False)

    # just format code
    format_parser = subparsers.add_parser("format")
    format_parser.add_argument("--check", action="store_true", default=False)

    # just install [prefix]
    install_parser = subparsers.add_parser("install")
    install_parser.add_argument("--prefix", default="")
    install_parser.add_argument("--no-build", action="store_true", default=False)

    # just uninstall [prefix]
    uninstall_parser = subparsers.add_parser("uninstall")
    uninstall_parser.add_argument("--prefix", default="")

    return parser.parse_args()

def main():
    args = parse_args()

    if args.mode not in ("format", "amalgamate", "headers"):
        ensure_windows_msvc_env()

    try:
        if args.mode == "config":
            do_config(args)

        elif args.mode == "switch":
            do_switch(args)

        elif args.mode == "build":
            do_build(args)

        elif args.mode == "run":
            do_run(args)

        elif args.mode == "test":
            do_test(args)

        elif args.mode in ("amalgamate", "headers"):
            do_amalgamate(args)

        elif args.mode == "format":
            do_format(args)

        elif args.mode == "install":
            do_install(args)

        elif args.mode == "uninstall":
            do_uninstall(args)
    except subprocess.SubprocessError:
        print(">>> Build Recipe Failed!")
        sys.exit(1)

if __name__ == "__main__":
    main()
