### Testing 

Unit testing infrastructure. Uses Google Test
#### Where tests may run and write

A test executable refuses to start unless the current directory is inside the build tree or the system temporary directory; `ctest` satisfies this. Each run then works in a new directory of its own, so files written by relative path land there. The directory is removed after a successful run and kept after a failed one. Set `MELO_TEST_OUTPUT_DIR` to choose where these directories are created; they are then always kept.

In CI, `tools/check-test-writes.py` fails the job if the tests write into the checkout or add entries to the home directory.
