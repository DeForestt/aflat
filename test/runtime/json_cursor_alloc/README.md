# json_cursor_alloc

Regression suite for the allocation-free JSON parse cursor.

`ParseCursor.next()` and `peek()` return `local option::<char>`. A
plain `option::<char>` return heap-boxes one option per character
read — measured at 100,001 allocations per 100,000 calls in a
cursor-pattern probe, and 824,100 allocations for 50 parses of a
16 KiB string field (~16,500 per parse, scaling with input length).
A `local` return allocates nothing per call (0 per 100,000 in the
same probe); the workload then measures 4,350 allocations total
(~87 per parse), all of it for the JSON values themselves and
independent of input length.

`main.af` pins this with a deterministic allocation-count bound
(500 per parse — ~6× above the measured fixed cost, ~33× below the
boxing cost), an exact decoded-length checksum, and a
zero-retention assertion. No wall-clock timing is asserted.
