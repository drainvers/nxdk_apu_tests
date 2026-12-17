# nxdk_apu_tests

Tests for the original Xbox MCPX APU (audio processing unit), built with
[nxdk](https://github.com/XboxDev/nxdk). Each test is meant to run both on a
real Xbox and on [xemu](https://github.com/xemu-project/xemu), so their
behavior can be compared, in the spirit of
[nxdk_pgraph_tests](https://github.com/abaire/nxdk_pgraph_tests).

## Tests

| Test | What it checks |
| --- | --- |
| [`apu_loop_offset`](apu_loop_offset/README.md) | A looping buffer voice whose loop offset (LBO) lies past its end offset (EBO). This setup hangs xemu ([xemu #361](https://github.com/xemu-project/xemu/issues/361)); what real hardware does with it is unknown. |

## Building

Each test builds on its own with nxdk in Docker or podman. Run `./build.sh`
in the test's folder. See the test's README for details.

## Hardware results wanted

The tests exist to find out what real hardware does. If you can run one on a
console, the test's README explains what to collect: each test writes a log
to the console's hard drive (`E:\xemu361\` for `apu_loop_offset`).

## License

MIT, see [LICENSE](LICENSE). `apu_loop_offset/common/font8x8.h` is a copy of
nxdk's public-domain 8x8 font (from
[dhepper/font8x8](https://github.com/dhepper/font8x8)) and keeps its own
notice.
