// Shared assertion for the filter unit tests.  CHECK() logs the failing line with a printf-style message through the
// enclosing test's Log and returns false from it.  Each test file includes this header and removes CHECK with #undef
// at its end, so the header has no include guard.

#define CHECK(Condition, Format, ...) \
   if (not (Condition)) { Log.error("Line %d: " Format, __LINE__ __VA_OPT__(,) __VA_ARGS__); return false; }
