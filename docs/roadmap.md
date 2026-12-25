# HolyD Roadmap

## Language Direction

HolyD aims to be what HolyC might have been if it had been designed
around D rather than C.

The language should remain small enough for systems programming while
providing the expressive syntax and useful abstractions found in D.
HolyD is not intended to be a fully compatible D implementation.

### Design Principles

- Prefer D syntax over C syntax where the languages differ.
- Retain HolyC-style types such as `I64`, `U64` and `U0`.
- Use `cast(Type)` rather than C-style casts.
- Use `p.field` rather than `p->field`.
- Use D-style arrays, slices, classes and constructors.
- Use modules and conditional compilation instead of a C preprocessor.
- Keep direct memory access and low-level programming possible.
- Document intentional differences from D.

## 1. Compiler and Toolchain

### Completed

- [x] Lexer, parser and AST
- [x] Bytecode compiler and VM
- [x] AST interpreter
- [x] Symbol resolution and semantic type analysis
- [x] C code generation
- [x] Shared x86-64 code generation
- [x] Target-specific ABI abstraction
- [x] GNU and NASM assembly generation
- [x] Windows x64 native compilation
- [x] Experimental direct PE64 generation

### Native Compilation

- [ ] Complete Linux x64 System V ABI support and testing
- [ ] Integrate NASM into the executable build pipeline
- [ ] Build the runtime as a separate static library
- [ ] Support Gaia's native ABI
- [ ] Implement an internal x86-64 instruction encoder
- [ ] Generate ELF64 and complete PE64 executables directly
- [ ] Object file and library generation
- [ ] Symbol resolution and relocation handling
- [ ] Remove the dependency on external assemblers and linkers

The current assembly backend uses boxed `HDValue` structures and the
existing C runtime. This is a bootstrap implementation, not the final
native representation.

### Compiler Tools

- [ ] Automated NASM and GNU assembly differential testing
- [ ] Control flow graph generation
- [ ] Improved compiler diagnostics
- [ ] Conditional compilation flags
- [ ] Debug information

## 2. Type System

- [ ] Native-sized integer and floating-point representations
- [ ] Structs, unions and enums
- [ ] Aggregate layout and alignment
- [ ] Pointer and reference types
- [ ] Associative arrays
- [ ] Type qualifiers (`const`, `immutable`)
- [ ] `alias` and `typeof`
- [ ] Stronger semantic type checking
- [ ] Typed native function calling conventions

Class declarations, constructors, methods and inheritance currently
work through the C backend. They still need implementing across the
remaining backends.

## 3. Expressions and Control Flow

### Implemented

- [x] Arithmetic and comparison operators
- [x] Logical, bitwise and shift operators
- [x] Compound assignment
- [x] Ternary expressions
- [x] Scalar casts
- [x] `if`, `else`, `while`, `for` and `foreach`
- [x] `break`, `continue` and `goto`

### Planned

- [ ] Bitwise complement
- [ ] Prefix and postfix operators with expression values
- [ ] `switch`, `case` and `default`
- [ ] `do` / `while`
- [ ] Labelled statements and loops
- [ ] Identity and membership operators
- [ ] Runtime assertions and compile-time type queries
- [ ] `scope(exit)`, `scope(success)` and `scope(failure)`
- [ ] Inline assembly access to local variables and symbols
```d
U0 Halt() {
  asm {
    hlt;
  }
}
```
## 4. Pointers and Arrays

HolyD will follow D's type-first declaration syntax.

```d
I64* pointer;
I64[10] fixed;
I64[] dynamic;
```

- [ ] Native pointer semantics
- [ ] Address-of and dereference operators
- [ ] Pointer arithmetic
- [ ] Automatic pointer dereferencing through member access
- [ ] Native fixed-array storage
- [ ] Dynamic arrays and non-copying slices
- [ ] Array properties (`.length`, `.ptr`, `.dup`, `.idup`)
- [ ] Bounds checking and explicit unsafe operations

Arrays already exist in the language, but their runtime representation
still needs to mature.

## 5. Functions and Modules

- [ ] Module declarations and import resolution
- [ ] Default function arguments
- [ ] `ref` and `out` parameters
- [ ] Function pointers and delegates
- [ ] D-style variadic functions
- [ ] Foreign function linkage through `extern(C)` and other ABIs
- [ ] Interfaces and method dispatch
- [ ] Class destructors and explicit allocation semantics
- [ ] `unittest` blocks

## 6. Compile-Time Features

- [ ] `version` and `debug` configurations
- [ ] `static if` and `static assert`
- [ ] Compile-time expressions and type queries
- [ ] Compile-time identifiers such as `__FILE__` and `__LINE__`
- [ ] Enforceable attributes such as `pure`, `nothrow`, `@safe` and `@nogc`
- [ ] Templates

HolyD will not use a textual C preprocessor.

## 7. Runtime and Standard Library

HolyD already provides graphics, windowing, input and UDP networking.

The standard library is intended to remain smaller and more direct than
D's Phobos library.

- [ ] Memory allocation and management
- [ ] File and filesystem operations
- [ ] Formatted output
- [ ] Mathematical functions
- [ ] String manipulation
- [ ] Collections and containers
- [ ] Platform-independent runtime interfaces
- [ ] A native Gaia runtime

Memory management and garbage collection policies are still open
design decisions.

## 8. Self-Hosting

The eventual goal is to rewrite the compiler in HolyD itself.

- [ ] Complete the language features needed to implement a compiler
- [ ] Compile HolyD programs without a C toolchain
- [ ] Rewrite the standard runtime in HolyD
- [ ] Implement the compiler in HolyD
- [ ] Compile the new compiler using the existing compiler
- [ ] Build subsequent compiler versions with themselves

HolyD should ultimately be capable of compiling HolyD, entirely
independently of the host C compiler.

## Target Platforms

| Target | Status |
|--------|--------|
| Windows x64 | Supported |
| Linux x64 | In development |
| Gaia x64 | Planned |

Gaia is an independent operating system with a custom kernel, not a
Unix-based operating system or Linux distribution.

32-bit targets are reserved but are not currently planned.
