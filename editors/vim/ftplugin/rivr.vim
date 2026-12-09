" rivr - Vim filetype plugin (STYLE.md indentation, formatting, diagnostics)
" Copyright (C) 2026 René Rebe <rene@exactco.de>
" SPDX-License-Identifier: GPL-2.0-only

if exists('b:did_ftplugin')
  finish
endif
let b:did_ftplugin = 1

setlocal expandtab
setlocal shiftwidth=4
setlocal softtabstop=4
setlocal tabstop=4
setlocal cindent
setlocal cinoptions=:0,l1,g0,(0,W4
setlocal commentstring=//\ %s
setlocal comments=sO:*\ -,mO:*\ \ ,exO:*/,s1:/*,mb:*,ex:*/,://
setlocal formatprg=rivr\ --format
setlocal errorformat=%f:%l:%c:\ %t%*[^:]:\ %m

let b:undo_ftplugin = 'setlocal et< sw< sts< ts< cin< cino< cms< com< fp< efm<'
