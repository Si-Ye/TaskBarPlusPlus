#pragma once
namespace tbpp {
// Built-in self test (--selftest). Prints "ok - ..." / "not ok - ..." lines, a final
// "RESULT pass=N fail=M" line, and returns the number of failed checks.
int runSelfTest();
}
