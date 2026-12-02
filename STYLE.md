# rivr code style

The layout of rivr source, as the standard library (`tests/lib/std.rv`,
`tests/lib/std/`) uses it. The language itself is described in README.md.

## Layout

- Indentation is 4 spaces, no tabs. Lines stay within about 100 columns
  (a long string literal may exceed them); a longer expression breaks
  after an operator or a comma, the continuation indented one more level.
- Braces open on the line of what they belong to: `fn ... {`, `if c {`,
  `while c {`, `for (...) {`, `switch x {`, `struct S {`.
- A statement block never stands on one line: the body goes on its own
  lines and `}` on a line of its own. `} else {` and `} else if c {` stay
  on one line. Statement bodies are always blocks, also for one statement.

  ```
  if n == cap {
      flush();
  } else {
      total += 1;
  }
  ```

- An `if` that gives a value may stay on one line when it is short:
  `isize m = if a < b { a } else { b };`, `byte(if up { 'E' } else 'e');`.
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
- One statement per line. `switch` and `inline switch` put their `case`
  and `default` labels at the level of the `switch`, the statements
  below them one level deeper.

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
  type. Such a declarator list has no initializer (its names start at
  zero); a name with an initial value is declared on its own,
  `isize i = n;`.

  ```
  pub struct Sink {
      *u8 buf;
      isize cap, n, total;
      i64 fd;
  }
  ```

- A struct lists its fields first, then constructors, the destructor and
  the member functions.

## Names

- Functions, member functions, variables, fields and modules are
  lower case with underscores (`mem_move`, `find_byte`, `two_way`).
- Structs, unions and enums and their values are capitalized words
  (`Sink`, `Str`, `ListHead`, `Dir.North`); generic type parameters are
  single capitals (`T`).
- Constants are upper case with underscores (`OUTCAP`, `F_LEFT`,
  `NR_OPENAT`).

## Comments

- Minimal, as in the compiler: none for trivial lines, a one-line (at
  most two-line) comment above a complex part or a function whose
  purpose its name does not tell. Short trailing comments explain a
  field or constant (`const u8 F_NEG = 16;  // a negative value`).
- A file starts with a comment on what it is, then the copyright and
  `SPDX-License-Identifier: GPL-2.0-only` lines.
