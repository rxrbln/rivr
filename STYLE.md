# rivr code style

The layout of rivr source, as the standard library (`lib/std.rv`,
`lib/std/`) uses it. The language itself is described in README.md.
`rivr --format -i FILE...` puts files in this layout (README.md,
"Formatter"); `make test` checks the tree with `rivr --format --check`.

## Layout

- Indentation is 4 spaces, no tabs. Lines stay within about 100 columns
  (a long string literal may exceed them); a longer expression breaks
  after an operator or a comma, the continuation indented one more level;
  in the head of a statement that opens a body (`if`, `else if`, `while`,
  `for`, `switch`, a function's parameters before its body, a `struct`
  header) two more, so it stands apart from the body:

  ```
  if (ix > 0x7ff00000 || (ix == 0x7ff00000 && lx != 0) || iy > 0x7ff00000 ||
          (iy == 0x7ff00000 && ly != 0))
      return x + y;
  ```

- Braces open on the line of what they belong to: `fn ... {`, `if c {`,
  `while c {`, `for (...) {`, `switch x {`, `struct S {`.
- A body of one statement has no braces: the condition in parentheses,
  the statement on the next line, one level deeper (`if (c)`, `else`,
  `while (c)`, `for (...)`); that statement is a simple one, or a loop
  or an `if` without `else` with such a body. A body of more than one
  statement, of a comment and a statement, or of another compound
  statement is a block over several lines, `}` on a line of its own; a
  block never stands on one line (an empty one is `{}`). `} else {` and
  `} else if c {` stay on one line; when one branch of an `if` chain
  needs a block, every branch gets one, and a branch before `else` that
  would end in an `if` without `else` keeps its block.

  ```
  if (n == 0)
      return;
  while (s[i] != 0)
      i += 1;

  if n == cap {
      flush();
      total += 1;
  } else {
      n += 1;
  }
  ```

- An `if` that gives a value, with single-expression branches, takes its
  condition in parentheses and no braces, like a C conditional:
  `isize m = if (a < b) a else b;`, `byte(if (up) 'E' else 'e');`,
  `if (m < 0) -1 else if (m == 0) 0 else 1`. Braces remain for branches
  with statements, a branch that is itself an `if`, and an `else` branch
  that an operator after it would extend (`if c { 1 } else { 2 } + 3`).
  `rivr --format` rewrites the braced form.
- A function whose body is one short expression is written on one line
  with the single-statement body `return expr;`, all others with a block
  over several lines:

  ```
  pub fn i64 close(i64 fd) return syscall(NR_CLOSE, fd);

  fn isize len() return n;
  ```

- A block-bodied function gives its result as its last expression,
  without `return` and `;`; `return` is for early exits and for several
  results (`return q, r;`).
- One statement per line. Consecutive assignments of the same value to
  targets of the same type are chained on one line:
  `o.recursive = o.preserve = o.no_deref = true;`. `switch` and `inline switch`
  put their `case` and `default` labels at the level of the `switch`, the
  statements below them one level deeper.

## Spacing

- Spaces around binary operators and `=`, after commas and after `;` in
  `for (...)`; none inside parentheses and brackets, none after unary
  operators (`-x`, `*p`, `&a[0]`, `!done`).
- One blank line between top-level items (functions, structs, groups of
  related constants or globals) and between the member functions of a
  struct (related one-line functions may stand together); inside a
  function one between its major steps. No blank line at the start or
  end of a block.

## Declarations

- Names of one type go on one line, `isize n, total;`, for locals,
  globals and struct fields, grouped by meaning rather than merely by
  type, also with initial values: `isize i = 2, j = 4;` (struct fields
  have none; names without one start at zero).

  ```
  pub struct Sink {
      *u8 buf;
      isize cap, n, total;
      i64 fd;
  }
  ```

- A struct lists its fields first, then constructors, the destructor and
  the member functions.
- A file defines its helpers before their users: types and small
  functions such as `fail` first, `main` last.
- No hardcoded capacity numbers: a fixed array's length is written once,
  in its declaration or a named constant, and loop bounds, offsets and
  lengths over it come from `countof` (element counts, `countof(a)`,
  `countof(s.rows[0])`), `sizeof` (bytes) or that constant: `[sizeof(i64)
  * 5 / 2]u8 d; isize end = sizeof(d) as isize;`, not `[20]u8 d;` with
  `d[19 - n]`, and `countof(tab)` rather than `sizeof(tab) / sizeof(u64)`.
  A length derived from another lives in a local `const` where only one
  function uses it.
- Constants are written in their shortest readable form: all ones as
  `~0` (the width from the context), a single bit as `1 << 63`, a mask of
  the low bits as `(1 << n) - 1`, rather than long hexadecimal literals
  (`0xffffffffffffffff`); `-1 as u64` also works, as an unsigned type
  takes a negative value only through an explicit `as`. Among other
  hexadecimal values (a table of boundary values, bit patterns compared
  in sequence) all ones stays `0xffffffff` as well, so the block reads
  uniformly: symmetry first.
- Large sizes, units and powers are written as readable constant
  expressions rather than long decimal literals: `64 * 1024`,
  `1024 * 1024` (or `1 << 20`), `1024 * 1024 * 1024` (or `1 << 30`),
  `1000 * 1000 * 1000`, `180 * 86400`, rather than `65536`, `1048576`,
  `1073741824`, `1000000000` or `15552000`.
- A set of bits is a `flags enum` (printf's `Flag`), not integer
  constants; a flags value as a condition needs no `!= 0`.
- Functions that report success or failure return `bool` (`true` on
  success, `false` on failure), not `0`/`1` integers; `main` tracks its
  exit code in `isize status = 0;` (`if (!step(...)) status = 1;`) and
  returns `status` directly without `as isize` casts.

## Names

- Functions, member functions, variables, fields and modules are
  lower case with underscores (`mem_move`, `find_byte`, `two_way`).
- Structs, unions and enums and their values are capitalized words
  (`Sink`, `Str`, `ListHead`, `Dir.North`); generic type parameters are
  single capitals (`T`).
- Constants are upper case with underscores (`OUTCAP`, `O_RDONLY`,
  `NR_OPENAT`).

## Comments

- Minimal, as in the compiler: none for trivial lines, a one-line (at
  most two-line) comment above a complex part or a function whose
  purpose its name does not tell. Short trailing comments explain a
  field or constant (`const u8 F_NEG = 16;  // a negative value`), those
  of consecutive lines aligned two spaces after the longest code.
- A file starts with a comment on what it is, then the copyright and
  `SPDX-License-Identifier: GPL-2.0-only` lines.

## C++ sources

The compiler and the C++ test tools (`.cc`, `.h`) are formatted by
`clang-format` with the repository's `.clang-format` (LLVM based, 2-space
indent, no column limit, short functions on one line, no braces around a
single statement, which goes on the line after its `if`, `else`, `for`,
`while`): run `clang-format -i` on the files a change touches. The same
rule on sizes holds: a table is sized by its initializer (`static const u16
ops[] = {...}`), loops over it use `countof(ops)` (`comp/util.h`), and a
size shared between files is one named constant (`REG_NAME_SIZE`, `MI_OPS`
in `codegen/target.h`). The C benchmark drivers and the third-party
benchmark sources keep their own layout.
