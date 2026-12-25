# HolyD
## Introduction

HolyD is a reimagining of HolyC, exploring what the language might
look like if it had been designed around D's syntax instead of C.

Originally developed for [Gaia](https://github.com/CodeByRiley/Gaia),
my experimental x86-64 operating system with a custom kernel built
from scratch, HolyD is now a standalone language, bytecode VM and
native compiler written in C.

## Features

- Top-level execution and optional semicolons
- Explicit types, type inference and casting
- Functions, recursion, arrays and strings
- D-style `foreach`, constructors and classes
- Control flow, including `break`, `continue` and `goto`
- Built-in graphics, windowing, input and UDP networking
- Bytecode execution, C generation and x86-64 assembly generation

Classes currently require the C backend.

## Roadmap

- [x] Bytecode VM and C backend
- [x] Semantic analysis and type inference
- [x] GNU and NASM assembly generation
- [x] Windows x64 native compilation
- [ ] Linux and Gaia x64 native compilation
- [ ] Direct machine code generation
- [ ] Complete PE64 and ELF64 executable generation
- [ ] Self-hosting compiler

See the [development roadmap](docs/roadmap.md) for more details.

## Examples

The [samples](samples/) and [tests](tests/) directories contain
examples of the language syntax, graphics, networking and other
implemented features.

![HolyD GUI](docs/gui.png)

## Building

### Requirements

- GCC or a compatible C compiler
- GNU Make
- SDL3 and pkg-config on Linux
- MinGW-w64 on Windows

### Compilation

```bash
git clone https://github.com/CodeByRiley/HolyD.git
cd HolyD
make
```

### Targets

| Target | Status |
|--------|--------|
| Windows x64 | Supported |
| Linux x64 | In development |
| Gaia x64 | Planned |

HolyD runs on Windows and Linux. Native assembly output currently
targets Windows x64 and requires the HolyD runtime.

## Usage

```bash
# Execute a program
./holyd tests/hello.hd

# Generate C
./holyd --emit-c tests/hello.hd

# Generate GNU assembly
./holyd -S tests/hello.hd

# Generate NASM assembly
./holyd -S --asm-syntax nasm tests/hello.hd

# List supported targets and options
./holyd --supported-targets
./holyd --help

# Run tests
make test
make difftest
```

On Windows, use `holyd.exe` instead.

## Future

I want HolyD to retain the simplicity and low-level nature of HolyC
while embracing the more expressive syntax and features of D.

The long-term goal is a language capable of both scripting and systems
programming, with an independent native compiler that does not rely on
external assemblers or linkers.

Eventually, HolyD will be written in HolyD.

Licensed under the [MIT License](LICENSE).