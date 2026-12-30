#!/usr/bin/env python3
"""Генератор stub-библиотек для baseline-сборки в песочнице без Mesa/SDL-deps.

Зачем: в песочнице нет libGL и транзитивных библиотек libSDL2.so
(asound/pulse/wayland/xkbcommon/...). Линковка против настоящих
библиотек невозможна, а для проверки «весь код компилируется и
линкуется» достаточно stub-.so с теми же soname/символами/версиями.
Бинарь с такими стабами стартует (--help работает), но полноценно
играть в нём нельзя — для этого нужны настоящие Mesa/ALSA/etc.

Режимы:
  gen_stub_libs.py sdl <libdir> <libSDL2.so>
      Парсит UND-символы libSDL2.so (objdump -T), группирует по
      библиотекам (версия/префикс символа) и собирает стабы
      <libdir>/<soname> с version script'ами, где нужны версии.
  gen_stub_libs.py gl <build-objects-dir> <libdir>
      Собирает nm -u по всем .o и генерирует libGL.so со всеми
      найденными gl*/glew* символами (soname libGL.so.1).

Использование см. в tests/p2p/BASELINE.md и build_sandbox.sh.
"""
import re
import subprocess
import sys
import os


def assign_lib(ver, sym):
    """К какой отсутствующей soname относится UND-символ libSDL2.so."""
    if ver and ver.startswith('GLIBC'):
        return None  # есть в системе
    if ver == 'ALSA_0.9' or sym.startswith('snd_'):
        return 'libasound.so.2'
    if ver == 'PULSE_0' or sym.startswith('pa_'):
        return 'libpulse.so.0'
    if ver == 'V_0.5.0' or sym.startswith('xkb_'):
        return 'libxkbcommon.so.0'
    if ver and 'samplerate' in ver:
        return 'libsamplerate.so.0'
    if sym.startswith('wl_cursor_'):
        return 'libwayland-cursor.so.0'
    if sym.startswith('wl_egl_'):
        return 'libwayland-egl.so.1'
    if sym.startswith('wl_'):
        return 'libwayland-client.so.0'
    if sym.startswith('libdecor_'):
        return 'libdecor-0.so.0'
    if sym.startswith('drm'):
        return 'libdrm.so.2'
    if sym.startswith('gbm_'):
        return 'libgbm.so.1'
    if sym.startswith('XFixes'):
        return 'libXfixes.so.3'
    if sym.startswith('XRR'):
        return 'libXrandr.so.2'
    if sym.startswith('Xcursor'):
        return 'libXcursor.so.1'
    if sym.startswith('XScreenSaver') or sym.startswith('Xss'):
        return 'libXss.so.1'
    if re.match(r'XI[A-Z]', sym):
        return 'libXi.so.6'
    return None  # libX11/libXext/libc/libm есть в системе


def build_stub(libdir, soname, groups):
    """groups: {version_or_None: [symbols]} -> libdir/soname с нужными версиями."""
    all_syms = sorted({s for ss in groups.values() for s in ss})
    workdir = '/tmp/stub_libs_build'
    os.makedirs(workdir, exist_ok=True)
    src = os.path.join(workdir, soname + '.c')
    with open(src, 'w') as f:
        f.write(f"/* stub {soname} для baseline-линковки в песочнице */\n")
        for s in all_syms:
            f.write(f"void {s}(void) {{}}\n")
    cmd = ['gcc', '-shared', '-fPIC', f'-Wl,-soname,{soname}',
           '-o', os.path.join(libdir, soname), src]
    named = {v: ss for v, ss in groups.items() if v != 'None'}
    if named:
        # Версионный скрипт: узел на каждую версию; неверсионные символы
        # кладём в первый узел (неверсионная ссылка биндится на default @@).
        first = True
        map_path = os.path.join(workdir, soname + '.map')
        with open(map_path, 'w') as f:
            for ver, ss in named.items():
                syms = set(ss)
                if first and 'None' in groups:
                    syms |= set(groups['None'])
                first = False
                f.write(f"{ver} {{\n  global:\n")
                for s in sorted(syms):
                    f.write(f"    {s};\n")
                f.write("  local: *;\n};\n")
        cmd.append(f'-Wl,--version-script={map_path}')
    r = subprocess.run(cmd, capture_output=True, text=True)
    status = 'OK' if r.returncode == 0 else f"FAIL: {r.stderr.strip()[:300]}"
    print(f"{soname}: {status} ({len(all_syms)} syms)")


def mode_sdl(libdir, sdl_path):
    out = subprocess.run(['objdump', '-T', sdl_path], capture_output=True, text=True).stdout
    groups = {}
    for line in out.splitlines():
        m = re.search(r'\*UND\*\s+0+\s+(?:\(([^)]+)\)|Base)\s+(\S+)', line)
        if not m:
            continue
        ver, sym = m.group(1), m.group(2)
        lib = assign_lib(ver, sym)
        if lib:
            groups.setdefault(lib, {}).setdefault(str(ver), []).append(sym)
    for lib in sorted(groups):
        build_stub(libdir, lib, groups[lib])


def mode_gl(objects_dir, libdir):
    r = subprocess.run(
        f"find {objects_dir} -name '*.o' -print0 | xargs -0 nm -u 2>/dev/null",
        shell=True, capture_output=True, text=True)
    syms = sorted({line.split()[-1] for line in r.stdout.splitlines()
                   if len(line.split()) >= 2
                   and re.match(r'^(gl|glew|egl|glX|glu)[A-Za-z0-9_]*$', line.split()[-1])})
    build_stub(libdir, 'libGL.so', {None: syms})
    linkname = os.path.join(libdir, 'libGL.so.1')
    if not os.path.exists(linkname):
        os.symlink('libGL.so', linkname)


if __name__ == '__main__':
    if len(sys.argv) < 4:
        print(__doc__)
        sys.exit(1)
    if sys.argv[1] == 'sdl':
        mode_sdl(sys.argv[2], sys.argv[3])
    elif sys.argv[1] == 'gl':
        mode_gl(sys.argv[2], sys.argv[3])
    else:
        sys.exit(f"unknown mode: {sys.argv[1]}")
