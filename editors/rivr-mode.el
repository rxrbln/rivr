;;; rivr-mode.el --- Major mode for the rivr programming language -*- lexical-binding: t; -*-

;; Copyright (C) 2026 René Rebe <rene@exactco.de>
;; SPDX-License-Identifier: GPL-2.0-only

;; Author: René Rebe <rene@exactco.de>
;; Keywords: languages
;; Package-Requires: ((emacs "26.1"))

;;; Commentary:

;; Major mode for editing rivr (.rv) source files:
;; - Syntax highlighting for keywords, primitive types, builtins, literals,
;;   type/function declarations, and C/C++ comments.
;; - 4-space indentation matching STYLE.md.
;; - `rivr-format-buffer' (C-c C-f) via `rivr --format'.
;; - `imenu' navigation and `compilation-mode' error matching.
;;
;; Setup in init.el:
;;   (add-to-list 'load-path "/path/to/rivr/editors")
;;   (require 'rivr-mode)

;;; Code:

(require 'compile)

(defgroup rivr nil
  "Major mode for editing rivr source code."
  :group 'languages
  :prefix "rivr-")

(defcustom rivr-indent-offset 4
  "Number of spaces for each indentation step in `rivr-mode'."
  :type 'integer
  :safe #'integerp
  :group 'rivr)

(defcustom rivr-compiler "rivr"
  "Path or name of the rivr compiler executable."
  :type 'string
  :group 'rivr)

(defvar rivr-mode-syntax-table
  (let ((st (make-syntax-table)))
    (modify-syntax-entry ?_  "_" st)
    (modify-syntax-entry ?\\ "\\" st)
    (modify-syntax-entry ?\" "\"" st)
    (modify-syntax-entry ?\' "\"" st)
    (modify-syntax-entry ?/  ". 124b" st)
    (modify-syntax-entry ?*  ". 23" st)
    (modify-syntax-entry ?\n "> b" st)
    (modify-syntax-entry ?+  "." st)
    (modify-syntax-entry ?-  "." st)
    (modify-syntax-entry ?%  "." st)
    (modify-syntax-entry ?<  "." st)
    (modify-syntax-entry ?>  "." st)
    (modify-syntax-entry ?&  "." st)
    (modify-syntax-entry ?|  "." st)
    (modify-syntax-entry ?^  "." st)
    (modify-syntax-entry ?~  "." st)
    (modify-syntax-entry ?!  "." st)
    (modify-syntax-entry ?=  "." st)
    (modify-syntax-entry ?\( "()" st)
    (modify-syntax-entry ?\) ")(" st)
    (modify-syntax-entry ?\[ "(]" st)
    (modify-syntax-entry ?\] ")[" st)
    (modify-syntax-entry ?\{ "(}" st)
    (modify-syntax-entry ?\} "){" st)
    st)
  "Syntax table for `rivr-mode'.")

(defconst rivr-keywords
  '("as" "auto" "break" "case" "const" "continue" "default" "defer"
    "else" "enum" "fn" "for" "if" "import" "inline" "private" "pub"
    "return" "static" "struct" "switch" "throw" "union" "virtual"
    "volatile" "while")
  "Keywords of the rivr language.")

(defconst rivr-types
  '("bool" "f16" "f32" "f64" "i8" "i16" "i32" "i64" "isize"
    "u8" "u16" "u32" "u64" "usize" "void")
  "Built-in primitive types of rivr.")

(defconst rivr-constants
  '("false" "null" "true")
  "Built-in constant literals of rivr.")

(defconst rivr-builtins
  '("abs" "alignof" "bitcast" "clz" "countof" "fma" "fround"
    "max" "min" "sizeof" "sqrt" "syscall")
  "Built-in operators and functions of rivr.")

(defvar rivr-font-lock-keywords
  `(
    ;; Contextual `flags' before `enum'
    ("\\<\\(flags\\)\\>[[:space:]]+\\<enum\\>" 1 font-lock-keyword-face)
    ;; Keywords, types, constants, builtins
    (,(regexp-opt rivr-keywords 'symbols) . font-lock-keyword-face)
    (,(regexp-opt rivr-types 'symbols) . font-lock-type-face)
    (,(regexp-opt rivr-constants 'symbols) . font-lock-constant-face)
    (,(regexp-opt rivr-builtins 'symbols) . font-lock-builtin-face)
    ;; Type declarations: struct/union Name, enum [base] Name
    ("\\<\\(?:struct\\|union\\)\\>[[:space:]]+\\([A-Za-z_][A-Za-z0-9_]*\\)"
     1 font-lock-type-face)
    ("\\<enum\\>[[:space:]]+\\(?:[iu][0-9]+[[:space:]]+\\)?\\([A-Za-z_][A-Za-z0-9_]*\\)"
     1 font-lock-type-face)
    ;; Function declarations: fn [ret] name[<...>](
    ("\\<fn\\>[[:space:]]+\\(?:[^({;\n]*?[[:space:]*]\\)?\\([A-Za-z_][A-Za-z0-9_]*\\)[[:space:]]*\\(?:<[^>\n]*>\\)?[[:space:]]*("
     1 font-lock-function-name-face)
    ;; Destructors: ~Name(
    ("~\\([A-Za-z_][A-Za-z0-9_]*\\)[[:space:]]*("
     1 font-lock-function-name-face)
    ;; Labels: label: while / for
    ("^[[:space:]]*\\([A-Za-z_][A-Za-z0-9_]*\\):[[:space:]]*\\(?:while\\|for\\)\\>"
     1 font-lock-constant-face)
    ;; UpperCamelCase user types
    ("\\<\\([A-Z][A-Za-z0-9_]*\\)\\>" 1 font-lock-type-face)
    ;; Numeric literals (hex, binary, octal, decimal/float)
    ("\\<0[xX][0-9a-fA-F]+\\>" . font-lock-constant-face)
    ("\\<0[bB][01]+\\>" . font-lock-constant-face)
    ("\\<0[oO][0-7]+\\>" . font-lock-constant-face)
    ("\\<[0-9]+\\(?:\\.[0-9]+\\)?\\(?:[eE][+-]?[0-9]+\\)?\\>" . font-lock-constant-face))
  "Font-lock keyword specifications for `rivr-mode'.")

(defvar rivr-imenu-generic-expression
  '(("Functions"
     "^[[:space:]]*\\(?:pub[[:space:]]+\\)?\\(?:inline[[:space:]]+\\)?\\(?:static[[:space:]]+\\)?\\(?:virtual[[:space:]]+\\)?fn[[:space:]]+\\(?:[^({;\n]*?[[:space:]*]\\)?\\([A-Za-z_][A-Za-z0-9_]*\\)[[:space:]]*\\(?:<[^>\n]*>\\)?[[:space:]]*("
     1)
    ("Structs" "^[[:space:]]*\\(?:pub[[:space:]]+\\)?struct[[:space:]]+\\([A-Za-z_][A-Za-z0-9_]*\\)" 1)
    ("Unions"  "^[[:space:]]*\\(?:pub[[:space:]]+\\)?union[[:space:]]+\\([A-Za-z_][A-Za-z0-9_]*\\)" 1)
    ("Enums"   "^[[:space:]]*\\(?:pub[[:space:]]+\\)?\\(?:flags[[:space:]]+\\)?enum[[:space:]]+\\(?:[iu][0-9]+[[:space:]]+\\)?\\([A-Za-z_][A-Za-z0-9_]*\\)" 1))
  "Imenu patterns for `rivr-mode'.")

(defun rivr-indent-line ()
  "Indent current line according to `rivr-indent-offset' and brace nesting."
  (interactive)
  (let* ((savep (> (current-column) (current-indentation)))
         (indent
          (save-excursion
            (back-to-indentation)
            (let* ((ppss (syntax-ppss))
                   (depth (nth 0 ppss))
                   (in-comment (nth 4 ppss)))
              (cond
               (in-comment
                (save-excursion
                  (goto-char (nth 8 ppss))
                  (if (looking-at "/\\*")
                      (+ (current-column) 1)
                    (current-column))))
               (t
                (let ((base (* depth rivr-indent-offset)))
                  (when (looking-at "[]})]")
                    (setq base (max 0 (- base rivr-indent-offset))))
                  (when (looking-at "\\<\\(?:case\\|default\\)\\>[^A-Za-z0-9_]")
                    (setq base (max 0 (- base rivr-indent-offset))))
                  base)))))))
    (if savep
        (save-excursion (indent-line-to indent))
      (indent-line-to indent))))

(defun rivr-format-buffer ()
  "Format the current buffer using `rivr --format'."
  (interactive)
  (let* ((tmp (make-temp-file "rivr-fmt-" nil ".rv"))
         (errbuf (get-buffer-create "*rivr-format-errors*"))
         (orig-point (point))
         (orig-window-start (window-start)))
    (unwind-protect
        (progn
          (write-region (point-min) (point-max) tmp nil 'silent)
          (with-current-buffer errbuf (erase-buffer))
          (let ((status (call-process rivr-compiler nil (list t errbuf) nil
                                      "--format" "-i" tmp)))
            (if (zerop status)
                (progn
                  (insert-file-contents tmp nil nil nil t)
                  (goto-char (min orig-point (point-max)))
                  (set-window-start (selected-window)
                                    (min orig-window-start (point-max)))
                  (kill-buffer errbuf))
              (display-buffer errbuf)
              (user-error "rivr --format failed (exit %d)" status))))
      (when (file-exists-p tmp)
        (delete-file tmp)))))

(defvar rivr-mode-map
  (let ((map (make-sparse-keymap)))
    (define-key map (kbd "C-c C-f") #'rivr-format-buffer)
    map)
  "Keymap for `rivr-mode'.")

;; Register rivr diagnostics (file:line:col: error|warning|note:) in compilation-mode.
(add-to-list 'compilation-error-regexp-alist 'rivr)
(add-to-list 'compilation-error-regexp-alist-alist
             '(rivr "^\\([^:\n]+\\):\\([0-9]+\\):\\([0-9]+\\): \\(?:error\\|\\(warning\\)\\|\\(note\\)\\):"
                    1 2 3 (4 . 5)))

;;;###autoload
(define-derived-mode rivr-mode prog-mode "rivr"
  "Major mode for editing rivr programming language source files."
  :syntax-table rivr-mode-syntax-table
  (setq-local font-lock-defaults '(rivr-font-lock-keywords))
  (setq-local indent-line-function #'rivr-indent-line)
  (setq-local indent-tabs-mode nil)
  (setq-local tab-width rivr-indent-offset)
  (setq-local comment-start "// ")
  (setq-local comment-end "")
  (setq-local comment-start-skip "//+[[:space:]]*\\|/\\*+[[:space:]]*")
  (setq-local imenu-generic-expression rivr-imenu-generic-expression))

;;;###autoload
(add-to-list 'auto-mode-alist '("\\.rv\\'" . rivr-mode))

(provide 'rivr-mode)
;;; rivr-mode.el ends here
