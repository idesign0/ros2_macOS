#!/usr/bin/env bash
# ci_patch_libserial.sh <LIBSERIAL_SOURCE_DIR>
#
# Give LibSerial::BaudRate its high baud rates on macOS.
#
# Why: SerialPortConstants.h defines everything above BAUD_230400 behind #ifdef __linux__, because
# Linux predefines B460800..B4000000 and most other POSIX systems do not. Consumers that ask for one
# of them then fail to compile on macOS -- feetech_ros2_driver wants BAUD_1000000:
#   error: no member named 'BAUD_1000000' in 'LibSerial::BaudRate'
#
# Darwin does not need those constants to exist. Its termios speeds ARE the literal baud rate --
# B230400 is 230400, verified on macOS 27.2 -- and cfsetspeed() accepts an arbitrary speed_t, so the
# same enumerators can be spelled with their own values. Same enum, same meaning, no new API and no
# behaviour change for Linux, whose branch is left exactly as it was.
#
# Idempotent: re-running finds the marker and does nothing.
set -euo pipefail
SRC="${1:?usage: ci_patch_libserial.sh <source dir>}"
HDR="$SRC/src/libserial/SerialPortConstants.h"

if [ ! -f "$HDR" ]; then
  echo "ci_patch_libserial: WARNING: $HDR not found; baud rates not patched" >&2
  exit 0
fi
if grep -q 'ci-apple-baud' "$HDR"; then
  echo "ci_patch_libserial: already patched"
  exit 0
fi
if ! grep -q '^#endif // __linux__' "$HDR"; then
  echo "ci_patch_libserial: WARNING: '#endif // __linux__' not found; upstream layout changed" >&2
  exit 0
fi

python3 - "$HDR" <<'PY'
import sys, pathlib
p = pathlib.Path(sys.argv[1]); s = p.read_text()
marker = '#endif // __linux__'
block = '''#elif defined( __APPLE__ )  // ci-apple-baud
        // Darwin's termios speeds are the literal rate (B230400 == 230400) and cfsetspeed() takes
        // an arbitrary speed_t, so the rates Linux predefines above B230400 are given here as their
        // own values rather than as constants the platform does not declare.
        BAUD_460800  = 460800,
        BAUD_500000  = 500000,
        BAUD_576000  = 576000,
        BAUD_921600  = 921600,
        BAUD_1000000 = 1000000,
        BAUD_1152000 = 1152000,
        BAUD_1500000 = 1500000,
        BAUD_2000000 = 2000000,
        BAUD_2500000 = 2500000,
        BAUD_3000000 = 3000000,
        BAUD_3500000 = 3500000,
        BAUD_4000000 = 4000000,
'''
assert s.count(marker) == 1, f'expected one {marker}, found {s.count(marker)}'
s = s.replace(marker, block + marker, 1)
p.write_text(s)
print('ci_patch_libserial: added 12 Apple baud enumerators to LibSerial::BaudRate')
PY


# --- result_of / invoke_result_t ------------------------------------------------------------------
# SerialPort.h declares call_with_retry() with the result_of trait, which C++20 removed, so a consumer
# compiling the header as C++20 -- feetech_ros2_driver sets cxx_std_20 -- fails with "no type named
# result_of in namespace std".
#
# The replacement has to be conditional, not unconditional. invoke_result_t is C++17, and consumers
# older than that exist: andino_base compiles as C++14 and an unconditional swap broke it with
# "no template named 'invoke_result_t' in namespace 'std'". So both spellings stay, selected on
# __cplusplus. libserial's own build is C++17, and the header is what consumers compile.
python3 -I - "$1" <<'INNER'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
p = root / 'src' / 'libserial' / 'SerialPort.h'
if not p.exists():
    p = next(root.rglob('SerialPort.h'))
s = p.read_text()
TRAIT = 'std::result' + '_of'
if 'ci-invoke-result' in s:
    print('ci_patch_libserial: invoke_result already patched')
else:
    n = s.count(TRAIT)
    assert n == 2, 'expected 2 uses in SerialPort.h, found %d' % n
    s = s.replace(
        '    typename ' + TRAIT + '<Fn(Args...)>::type\n',
        '    // ci-invoke-result: C++20 removed result_of; invoke_result_t is C++17, so a C++14\n'
        '    // consumer (andino_base) needs the old spelling kept alongside it.\n'
        '#if __cplusplus >= 201703L\n'
        '    std::invoke_result_t<Fn, Args...>\n'
        '#else\n'
        '    typename ' + TRAIT + '<Fn(Args...)>::type\n'
        '#endif\n')
    s = s.replace(
        '        using result_type = typename ' + TRAIT + '<Fn(Args...)>::type ;',
        '#if __cplusplus >= 201703L\n'
        '        using result_type = std::invoke_result_t<Fn, Args...> ;\n'
        '#else\n'
        '        using result_type = typename ' + TRAIT + '<Fn(Args...)>::type ;\n'
        '#endif')
    assert 'ci-invoke-result' in s and s.count(TRAIT) == 2, 'both spellings should remain'
    p.write_text(s)
    print('ci_patch_libserial: invoke_result_t under __cplusplus >= 201703L, result_of kept below it')
INNER
