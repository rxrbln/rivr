" rivr - Vim syntax file for the rivr programming language
" Copyright (C) 2026 René Rebe <rene@exactco.de>
" SPDX-License-Identifier: GPL-2.0-only
"
" Setup in ~/.vimrc:
"   set rtp+=/path/to/rivr/editors/vim

if exists('b:current_syntax')
  finish
endif

" Keywords
syn keyword rivrConditional if else switch case default
syn keyword rivrRepeat      while for
syn keyword rivrKeyword     fn return break continue defer throw as
syn keyword rivrStorage     const auto inline volatile pub static private virtual
syn keyword rivrStructure   struct union enum
syn keyword rivrInclude     import
syn match   rivrStorage     '\<flags\>\ze\s\+\<enum\>'

" Built-in primitive types
syn keyword rivrType        bool void isize usize
syn keyword rivrType        i8 i16 i32 i64 u8 u16 u32 u64
syn keyword rivrType        f16 f32 f64

" Built-in constants & builtins
syn keyword rivrBoolean     true false
syn keyword rivrConstant    null
syn keyword rivrBuiltin     sizeof alignof countof bitcast syscall
syn keyword rivrBuiltin     sqrt abs min max fma clz fround

" Declarations: struct/union/enum names, functions, destructors, loop labels
syn match   rivrTypeDecl    '\<\%(struct\|union\)\>\s\+\zs[A-Za-z_][A-Za-z0-9_]*'
syn match   rivrTypeDecl    '\<enum\>\s\+\%([iu]\d\+\s\+\)\?\zs[A-Za-z_][A-Za-z0-9_]*'
syn match   rivrFunction    '\<fn\>\s\+\%([^({;\n]*[ \t*]\)\?\zs[A-Za-z_][A-Za-z0-9_]*\ze\s*\%(<[^>\n]*>\)\?\s*('
syn match   rivrFunction    '\~\zs[A-Za-z_][A-Za-z0-9_]*\ze\s*('
syn match   rivrLabel       '^\s*\zs[A-Za-z_][A-Za-z0-9_]*\ze:\s*\%(while\|for\)\>'

" UpperCamelCase user types
syn match   rivrUserType    '\<[A-Z][A-Za-z0-9_]*\>'

" Operators (including rotate <<< >>>)
syn match   rivrOperator    '<<<=\|>>>=\|<<<\|>>>\|<<=\|>>=\|<<\|>>\|==\|!=\|<=\|>=\|&&\|||\|[+\-*/%&|^~!=<>]\|\.\.\.'

" Numeric literals
syn match   rivrNumber      '\<0[xX][0-9a-fA-F]\+\>'
syn match   rivrNumber      '\<0[bB][01]\+\>'
syn match   rivrNumber      '\<0[oO][0-7]\+\>'
syn match   rivrNumber      '\<\d\+\>'
syn match   rivrFloat       '\<\d\+\.\d\+\%([eE][+-]\?\d\+\)\?\>'
syn match   rivrFloat       '\<\d\+[eE][+-]\?\d\+\>'

" Strings & character literals
syn match   rivrEscape      display contained '\\\%([nrt0\\''"abfv]\|x[0-9a-fA-F]\{2}\|[0-7]\{1,3}\)'
syn region  rivrString      start=+"+ skip=+\\\\\|\\"+ end=+"+ contains=rivrEscape,@Spell
syn region  rivrCharacter   start=+'+ skip=+\\\\\|\\'+ end=+'+ contains=rivrEscape

" Comments
syn keyword rivrTodo        contained TODO FIXME XXX NOTE
syn region  rivrComment     start='//' end='$' contains=rivrTodo,@Spell
syn region  rivrComment     start='/\*' end='\*/' contains=rivrTodo,@Spell

" Highlight links
hi def link rivrConditional Conditional
hi def link rivrRepeat      Repeat
hi def link rivrKeyword     Keyword
hi def link rivrStorage     StorageClass
hi def link rivrStructure   Structure
hi def link rivrInclude     Include
hi def link rivrType        Type
hi def link rivrTypeDecl    Type
hi def link rivrUserType    Type
hi def link rivrFunction    Function
hi def link rivrLabel       Label
hi def link rivrBoolean     Boolean
hi def link rivrConstant    Constant
hi def link rivrBuiltin     Special
hi def link rivrOperator    Operator
hi def link rivrNumber      Number
hi def link rivrFloat       Float
hi def link rivrEscape      SpecialChar
hi def link rivrString      String
hi def link rivrCharacter   Character
hi def link rivrComment     Comment
hi def link rivrTodo        Todo

let b:current_syntax = 'rivr'
