#!/usr/bin/env python3
"""[KONGO] T010: PSXRecomp c6d850a ships two Python tests that no CMakeLists registers, and its own
check_test_registration.cmake then refuses to configure. Excuse them (they are framework dev tests, not run by a
game build). Idempotent; stops if the anchor moved (Constitution art. VI).

    python patch_test_registration.py <psxrecomp dir>
"""
import pathlib
import sys

ANCHOR = "set(PSXRECOMP_TESTS_NOT_REGISTERED\n"
ADD = ('    "test_audited_region_cache.py|[KONGO] unregistered upstream at c6d850a; framework dev test"\n'
       '    "test_debug_transport.py|[KONGO] unregistered upstream at c6d850a; framework dev test"\n')


def main(argv):
    f = pathlib.Path(argv[1]) / "runtime" / "check_test_registration.cmake"
    s = f.read_text(encoding="utf-8")
    if "[KONGO]" in s:
        print("patch_test_registration: already applied")
        return 0
    if s.count(ANCHOR) != 1:
        print("patch_test_registration: anchor not found (PSXRecomp changed?)", file=sys.stderr)
        return 1
    f.write_text(s.replace(ANCHOR, ANCHOR + ADD), encoding="utf-8", newline="\n")
    print("patch_test_registration: applied")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
