#!/usr/bin/env python3
"""Keep loader entry and transport code outside application instrumentation."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def run(args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def run_expected_failure(args):
    proc = subprocess.run(args, capture_output=True, text=True)
    assert proc.returncode == 1, f"expected exit 1 from a configure error, got {proc.returncode}:\n{proc.stdout}"
    return proc.stderr + proc.stdout


def make_hook_provider(hook):
    (hook / "hook").mkdir(parents=True)
    (hook / "common").mkdir()
    (hook / "hook/ps3dk_run_hook.h").write_text(
        '#ifdef __cplusplus\nextern "C" {\n#endif\n'
        'int ps3dk_run_hook_start(int *, const char ***);\n'
        '#ifdef __cplusplus\n}\n#endif\n')
    (hook / "hook/ps3dk_run_appfs.c").write_text("int ps3dk_run_appfs_placeholder;\n")
    (hook / "hook/ps3dk_run_hook.c").write_text(
        'int ps3dk_run_hook_start(int *n, const char ***v) '
        '{ (void)n; (void)v; return 0; }\n')
    for name in ("net", "sha256", "hmac"):
        (hook / f"common/prn_{name}.c").write_text(
            f'int prn_{name}(int n) {{ return n + 1; }}\n')


def check(root, out):
    hook = out / "provider"
    make_hook_provider(hook)
    injector = f"{root}/tests/hardware/psgl-sample-boot/run-hook-inject.cmake"
    src = out / "src"
    src.mkdir()
    (src / "main.c").write_text('int main(void) { return 0; }\n')
    (src / "main.cpp").write_text('#include <stdio.h>\nint main() { printf("OK\\n"); }\n')
    (src / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.20)
project(loader_instrumentation C CXX)
add_library(net INTERFACE)
add_library(sysmodule_stub INTERFACE)
add_library(fs_stub INTERFACE)
add_library(sysutil_game_stub INTERFACE)
add_executable(c_sample main.c)
add_executable(cpp_sample main.cpp)
foreach(t c_sample cpp_sample)
  target_compile_options(${t} PRIVATE -finstrument-functions)
endforeach()
''')
    subdir_src = out / "subdir_src"
    subdir_src.mkdir()
    (subdir_src / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.20)
project(subdir_test C CXX)
add_library(net INTERFACE)
add_library(sysmodule_stub INTERFACE)
add_library(fs_stub INTERFACE)
add_library(sysutil_game_stub INTERFACE)
add_subdirectory(app)
''')
    app_dir = subdir_src / "app"
    app_dir.mkdir()
    (app_dir / "CMakeLists.txt").write_text('''project(subdir_app C CXX)
add_executable(subdir_app main.c)
add_executable(subdir_cpp main.cpp)
foreach(t subdir_app subdir_cpp)
  target_compile_options(${t} PRIVATE -finstrument-functions)
endforeach()
''')
    (app_dir / "main.c").write_text('int main(void) { return 0; }\n')
    (app_dir / "main.cpp").write_text('int main() { return 0; }\n')
    build_subdir = out / "build_subdir"
    configure_output = run(["cmake", "-S", str(subdir_src), "-B", str(build_subdir), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}"])
    # The nested project() in app/CMakeLists.txt must not cause a double walk.
    assert configure_output.count("hook linked into 2 target(s)") == 1, configure_output
    assert configure_output.count("hook linked into subdir_app") == 1, configure_output
    assert configure_output.count("hook linked into subdir_cpp") == 1, configure_output
    run(["cmake", "--build", str(build_subdir), "--parallel", "2"])
    for target in ("subdir_app", "subdir_cpp"):
        objects = list((build_subdir / "app" / f"CMakeFiles/{target}.dir").rglob("*.o"))
        assert len(objects) == 7, (target, objects)   # main, hook_main, hook, appfs, 3 common
        for obj in objects:
            symbols = run(["nm", "-u", str(obj)])
            is_app = obj.name in ("main.c.o", "main.cpp.o")
            instrumented = "__cyg_profile_func_enter" in symbols
            assert instrumented == is_app, (target, obj, symbols)
            assert ("__cyg_profile_func_exit" in symbols) == is_app, (target, obj, symbols)
        run([str(build_subdir / "app" / target)])

    build = out / "build"
    run(["cmake", "-S", str(src), "-B", str(build), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}"])
    run(["cmake", "--build", str(build), "--parallel", "2"])
    for target in ("c_sample", "cpp_sample"):
        objects = list((build / f"CMakeFiles/{target}.dir").rglob("*.o"))
        assert len(objects) == 7, (target, objects)   # main, hook_main, hook, appfs, 3 common
        for obj in objects:
            symbols = run(["nm", "-u", str(obj)])
            is_app = obj.name in ("main.c.o", "main.cpp.o")
            instrumented = "__cyg_profile_func_enter" in symbols
            assert instrumented == is_app, (target, obj, symbols)
            assert ("__cyg_profile_func_exit" in symbols) == is_app, (target, obj, symbols)
        result = subprocess.run([str(build / target)], capture_output=True, text=True)
        assert result.returncode == 0, (target, result.returncode, result.stdout, result.stderr)

    # A filter naming a target that lives in a subdirectory hooks only that target.
    build_filter = out / "build_filter"
    run(["cmake", "-S", str(subdir_src), "-B", str(build_filter), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}",
         "-DPS3DK_RUN_HOOK_TARGETS=subdir_cpp"])
    run(["cmake", "--build", str(build_filter), "--parallel", "2"])
    for target, expected_hooked in (("subdir_app", False), ("subdir_cpp", True)):
        objects = list((build_filter / "app" / f"CMakeFiles/{target}.dir").rglob("*.o"))
        app_obj = build_filter / "app" / f"CMakeFiles/{target}.dir" / ("main.c.o" if target == "subdir_app" else "main.cpp.o")
        assert app_obj.exists(), (target, objects)
        all_symbols = "\n".join(run(["nm", str(obj)]) for obj in objects)
        if expected_hooked:
            assert len(objects) == 7, (target, objects)   # main, hook_main, hook, appfs, 3 common
            assert "__wrap_main" in all_symbols, (target, all_symbols)
        else:
            assert len(objects) == 1, (target, objects)
            assert "ps3dk_sample_main" not in all_symbols and "main" in all_symbols, (target, all_symbols)
    run([str(build_filter / "app" / "subdir_cpp")])

    # A project with no executable target must fail to configure, not build silently.
    noex_src = out / "noex_src"
    noex_src.mkdir()
    (noex_src / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.20)
project(noex C)
add_library(net INTERFACE)
add_library(sysmodule_stub INTERFACE)
add_library(fs_stub INTERFACE)
add_library(sysutil_game_stub INTERFACE)
''')
    output = run_expected_failure(
        ["cmake", "-S", str(noex_src), "-B", str(out / "build_noex"), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}"])
    assert "no executable target" in output, output

    # A filter naming a target that exists nowhere must fail and name it.
    output = run_expected_failure(
        ["cmake", "-S", str(subdir_src), "-B", str(out / "build_missing"), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}",
         "-DPS3DK_RUN_HOOK_TARGETS=no_such_target"])
    assert "no_such_target" in output, output

    # A filter that names both a real target and a misspelled one must fail and name the misspelled one.
    output = run_expected_failure(
        ["cmake", "-S", str(subdir_src), "-B", str(out / "build_missing_mixed"), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}",
         "-DPS3DK_RUN_HOOK_TARGETS=subdir_cpp;no_such_target"])
    assert "no_such_target" in output, output

    # The same source directory added twice (different binary directories) cannot be reached a second time
    # by its source path; the injector must refuse it rather than hook the first instance twice.
    repeat_src = out / "repeat_src"
    (repeat_src / "app").mkdir(parents=True)
    (repeat_src / "app" / "main.c").write_text('int main(void) { return 0; }\n')
    (repeat_src / "app" / "CMakeLists.txt").write_text('add_executable(${APP_NAME} main.c)\n')
    (repeat_src / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.20)
project(repeat C)
add_library(net INTERFACE)
add_library(sysmodule_stub INTERFACE)
add_library(fs_stub INTERFACE)
add_library(sysutil_game_stub INTERFACE)
set(APP_NAME first)
add_subdirectory(app first)
set(APP_NAME second)
add_subdirectory(app second)
''')
    output = run_expected_failure(
        ["cmake", "-S", str(repeat_src), "-B", str(out / "build_repeat"), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}"])
    flat = " ".join(output.split())   # CMake wraps long messages
    assert "repeat_src/app is added more than once" in flat, output

    # net / sysmodule_stub defined as imported targets inside the sample's own subdirectory must still
    # resolve for the hooked target (and carry their usage requirements), and the build must link.
    local_src = out / "local_src"
    (local_src / "app").mkdir(parents=True)
    (local_src / "app" / "main.c").write_text('int main(void) { return 0; }\n')
    (local_src / "app" / "CMakeLists.txt").write_text('''add_library(net INTERFACE IMPORTED)
add_library(sysmodule_stub INTERFACE IMPORTED)
add_library(fs_stub INTERFACE IMPORTED)
add_library(sysutil_game_stub INTERFACE IMPORTED)
set_target_properties(net PROPERTIES INTERFACE_COMPILE_DEFINITIONS CHILD_NET_VISIBLE=1)
add_executable(child main.c)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/child-defs.txt" CONTENT "$<TARGET_PROPERTY:child,COMPILE_DEFINITIONS>")
''')
    (local_src / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.20)
project(local C)
add_subdirectory(app)
''')
    build_local = out / "build_local"
    run(["cmake", "-S", str(local_src), "-B", str(build_local), "-G", "Unix Makefiles",
         f"-DCMAKE_PROJECT_INCLUDE={injector}", f"-DPS3DK_RUN_HOOK_DIR={hook}"])
    run(["cmake", "--build", str(build_local), "--parallel", "2"])
    defs = (build_local / "child-defs.txt").read_text()
    assert "CHILD_NET_VISIBLE=1" in defs, defs
    assert "main=ps3dk_sample_main" not in defs, defs
    run([str(build_local / "app" / "child")])
    print("PASS: subdirectory fixtures discovered; filter, no-executable, unknown-target, repeated-directory and child-scope cases hold")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    if args.out:
        args.out.mkdir(parents=True, exist_ok=False)
        check(root, args.out.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="run-hook-inject-") as tmp:
            check(root, Path(tmp))
