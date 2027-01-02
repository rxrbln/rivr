# rivr

rivr is a systems programming language and a native compiler.
The compiler also accepts C and C++. It can write an executable
or run the program in memory. Both use the same code generator
and linker. No LLVM or external assembler is required.

## BUILD

Requires GNU make and a C++17 compiler.
Run `make` to build `build/rivr` with all backends.

## USAGE

Compile and run [hello.rv](tests/hello.rv).

```sh
build/rivr -O2 -o build/hello tests/hello.rv
build/hello
```

To run it directly, use `build/rivr --jit tests/hello.rv`.

Use `-c` to write an object file, `-g` to include debug information
and `-S` to print assembly.

## TARGETS

The default target is the host. To cross-compile for 64-bit ARM Linux,
select `arm64` and, optionally, a CPU model.

```sh
build/rivr --list-targets
build/rivr --target arm64 --list-cpus
build/rivr --target arm64 --cpu cortex-a53 -o build/hello.arm tests/hello.rv
```

## TESTS

`make test` runs the suite natively or under QEMU.
Limit the run with `TARGETS`, e.g. `make test TARGETS="x86-64 ppc"`.

## SEE ALSO

- [Language](HISTORY.md#core-language-v0) and [style](STYLE.md)
- [Implementation notes](NOTES.md) and [target list](NOTES.md#targets)
- [Benchmarks](PERF.md) and [history](HISTORY.md)

## LICENSE

Copyright (C) 2026 René Rebe <rene@exactco.de>.
[GPL-2.0-only](COPYING).
