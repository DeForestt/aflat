# uni_string_at

Regression suite for constant-time, length-delimited `uni_string.at()`.

`uni_string.at()` used to bounds-check against the stored size and then
delegate to `strings.str_at`, which recomputed the C-string length by
scanning to the first NUL on **every** call — O(n) per indexed access
and O(n²) for cursor-style consumers such as the JSON parser. It also
made indexing first-NUL-delimited: bytes after an embedded NUL read
as `'\0'`.

The fix loads the byte directly from the buffer once the stored-size
bounds check passes. The contract is now explicit:

- Indexing is **length-delimited** over the stored size. An embedded
  NUL is an ordinary byte; bytes after it are visible to `at()` and
  `try_at()`.
- `cstr()` remains the NUL-terminated interop view, and the raw `adr`
  helpers in `strings` (`len`, `str_at`, …) remain terminator-based —
  a raw pointer carries no length metadata and cannot be O(1).

`main.af` pins the indexing contract (bounds, `at`/`try_at`
agreement, UTF-8 byte indexing, growth/append/copy/clear, embedded
NUL). `json_long.af` covers the motivating workload: a 16 KiB string
field parsed repeatedly with a decoded-length checksum, a
zero-retention assertion, and a raw-NUL JSON input that must be
rejected as malformed.
