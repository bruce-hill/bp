% BP(1)
% Bruce Hill (*bruce@bruce-hill.com*)
% May 17 2021

# NAME

bp - Bruce\'s Parsing Expression Grammar tool

# SYNOPSIS

`bp` \[*options...*\] *pattern* \[\[`--`\] *files...*\]

# DESCRIPTION

`bp` is a tool that matches parsing expression grammars using a custom
syntax.

# OPTIONS

*pattern*
: The text to search for. The main argument for `bp` is a string literals which
  may contain BP syntax patterns. See the **STRING PATTERNS** section below.

`-w`, `--word` *word*
: Surround a string pattern with word boundaries (equivalent to `bp '{|}word{|}'`)

`-e`, `--explain`
: Print a visual explanation of the matches.

`-j`, `--jobs` *N*
: The number of processes that search files, from 1 to 256. By default, `bp`
uses two processes per hardware thread, up to 32, and fewer for small
searches. Use `-j 1` to search with a single process. `--inplace` and
`--explain` always use a single process.

`-l`, `--list-files`
: Print only the names of files containing matches instead of the matches
themselves.

`-c`, `--case`
: Perform pattern matching with case-sensitivity (the default is smart casing, i.e. case-insensitive, unless there are any uppercase letters present). Uppercase hexadecimal digits in escape sequences also count, so write `\u{e9}` instead of `\u{E9}` to keep a search case-insensitive.

`-i`, `--ignore-case`
: Perform pattern matching case-insensitively. Case is ignored for the letters of
every alphabet, one character at a time, so `é` matches `É`, but `ß` doesn't
match `ss`. Character ranges and escape sequences are always case-sensitive.
Matching doesn't depend on the locale, and text is always read as UTF-8.

`-I`, `--inplace`
: Perform filtering or replacement in-place (i.e. overwrite files with new
content).

`-r`, `--replace` *replacement*
: Replace all occurrences of the main pattern with the given string.

`-s`, `--skip` *pattern*
: While looking for matches, skip over *pattern* occurrences. This can be
useful for behavior like `bp -s string` (avoiding matches inside string
literals).

`-g`, `--grammar` *grammar-file*
: Load the grammar from the given file. See the `GRAMMAR FILES` section
for more info.

`-G`, `--git`
: Use `git` to get a list of files. Remaining file arguments (if any) are
passed to `git --ls-files` instead of treated as literal files.

`-B`, `--context-before` *N*
: The number of lines of context to print before each match (default: 0). See
`--context` below for details on `none` or `all`.

`-A`, `--context-after` *N*
: The number of lines of context to print after each match (default: 0). See
`--context` below for details on `none` or `all`.


`-C`, `--context` *N*
: The number of lines to print before and after each match (default: 0). If *N*
is `none`, print only the exact text of the matches. If *N* is **"all"**, print
all text before and after each match.

`-f`, `--format` *fancy*\|*plain*\|*bare*\|*file:line*\|*auto*
: Set the output format. *fancy* includes colors and line numbers, *plain*
prints line numbers with no coloring, *bare* prints only the match text,
*file:line* prints the filename and line number for each match (grep-style),
and *auto* (the default) uses *fancy* formatting when the output is a TTY and
*bare* formatting otherwise.

`-h`, `--help`
: Print the usage and exit.

*files...*
: The input files to search. If no input files are provided and data was piped
in, that data will be used instead. If neither are provided, `bp` will search
through all files in the current directory and its subdirectories
(recursively).


# STRING PATTERNS

One of the most common use cases for pattern matching tools is matching plain,
literal strings, or strings that are primarily plain strings, with one or two
patterns. `bp` is designed around this fact. The default mode for bp patterns
is "string pattern mode". In string pattern mode, all characters are
interpreted literally except for curly braces `{}`, which mark a region of BP
syntax patterns (see the **PATTERNS** section below). In other words, when
passing a search query to `bp`, you do not need to escape periods, quotation
marks, backslashes, or any other character, as long as it fits inside a shell
string literal. In order to match a literal `{`, you can either search for the
character literal: ``` {`{} ```, the string literal: `{"{"}`, or a pair of 
matching curly braces using the `braces` rule: `{braces}`.

Each `{}` region is a complete pattern, as if it were in parentheses. For
example, `foo{"x" / "y"}bar` matches **"fooxbar"** or **"fooybar"**. Named
captures and definitions can be used in later regions of the same string
pattern, e.g. `{@x=id} = {@x}`.


# PATTERNS

`bp` patterns are based off of a combination of Parsing Expression Grammars and
regular expression syntax. The syntax is designed to map closely to verbal
descriptions of the patterns, and prefix operators are preferred over suffix
operators (as is common in regex syntax). Patterns are whitespace-agnostic, so
they work the same regardless of whether whitespace is present or not, except
for string literals (`'...'` and `"..."`), character literals (`` ` ``), and
escape sequences (`\`). Whitespace between patterns or parts of a pattern
should be used for clarity, but it will not affect the meaning of the pattern.

*pat1 pat2*
: A sequence: *pat1* followed by *pat2*

*pat1* `/` *pat2*
: A choice: *pat1*, or if it doesn\'t match, then *pat2*

`.`
: The period pattern matches single character (excluding newline)

`^`
: Start of a line

`^^`
: Start of the text

`$`
: End of a line (does not include newline character)

`$$`
: End of the text

`_`
: Zero or more whitespace characters, including spaces and tabs, but not
newlines.

`__`
: Zero or more whitespace characters, including spaces, tabs, newlines, and
comments. Comments are undefined by default, but may be defined by a separate
grammar file. See the **GRAMMAR FILES** section for more info.

`"foo"`, `'foo'`
: The literal string **"foo"**. Single and double quotes are treated the same.
Escape sequences are not allowed.

`` ` ``*c*
: The literal character *c* (e.g. `` `@ `` matches the "@" character)

`` ` ``*c1*`-`*c2*
: The character range *c1* to *c2* (e.g. `` `a-z ``). Multiple ranges
can be combined with a comma (e.g. `` `a-z,A-Z ``). The characters are in order
of their Unicode codepoints, so `` `α-ω `` matches lowercase Greek letters
without accents.

`` ` ``*c1*`,`*c2*
: Any one of the given character or character ranges *c1* or *c2* (e.g. `` `a,e,i,o,u,0-9 ``)

`\`*esc*
: An escape sequence (e.g. `\n`, `\x1F`, `\033`, etc.)

`\`*esc1*`-`*esc2*
: An escape sequence range from *esc1* to *esc2* (e.g. `\x00-x1F`)

`\u{`*hex*`}`
: The character with a hexadecimal Unicode codepoint (e.g. `\u{e9}` matches
"é"). Codepoints can also form a range (e.g. `\u{3b1}-u{3c9}`). Other escape
sequences match single bytes, so `\xE9` doesn't match "é". A range can't mix
codepoints with bytes above `\x7F`.

`nodent`
: One or more newlines followed by the same indentation that occurs on the
current line. The next line can have more indentation after that. In a
replacement, use `\N` for a newline and the indentation of the line where the
match starts.

`curdent`
: The empty string, but a backreference to a capture that contains `curdent`
matches the current line's indentation in its place. For example, this pattern
would match Bash-style heredocs that start with "<<-FOO" and end with a line
containing only the starting indentation and the string "FOO":
`"<<-" @end=(curdent id) ..%\n (^@end$)`. Use it with `--case`, so that "foo"
doesn't end the heredoc.

`|`
: A word boundary (i.e. the edge of a word).

`(` *pat* `)`
: Parentheses can be used to delineate patterns, as in most languages.

`!` *pat*
: Not *pat* (don't match if *pat* matches here)

`[` *pat* `]`
: Maybe *pat* (match zero or one occurrences of *pat*)

*N* *pat*
: Exactly *N* repetitions of *pat* (e.g. `5 "x"` matches **"xxxxx"**)

*N* `-` *M* *pat*
: Between *N* and *M* repetitions of *pat* (e.g. `2-3 "x"` matches **"xx"** or
  **"xxx"**)

*N*`+` *pat*
: At least *N* or more repetitions of *pat* (e.g. `2+ "x"` matches **"xx"**,
  **"xxx"**, **"xxxx"**, etc.)

*N*`-` *pat*
: At most *N* repetitions of *pat* (e.g. `2- "x"` matches **""**, **"x"**, or
  **"xx"**)

`*` *pat*
: Any *pat*s (zero or more, e.g. `* "x"` matches **""**, **"x"**, **"xx"**,
  etc.)

`+` *pat*
: Some *pat*s (one or more, e.g. `+ "x"` matches **"x"**, **"xx"**, **"xxx"**,
  etc.)

*repeating-pat* `%` *sep*
: *repeating-pat* (see the examples above) separated by *sep* (e.g. `*word %
  ","` matches zero or more comma-separated words)

`..` *pat*
: Any text (except newlines) up to and including *pat*. This is a non-greedy
  match and does not span newlines. If `..` is at the end of a group, it stops
  at the pattern that follows the group (e.g. `("a" / ..) "c"`). If no pattern
  follows, or if `..` is at the end of a definition, it stops at the end of the
  line. An operator like `>` or `!` applies only to the `..`, so `>.. "x"` looks
  ahead to the end of the line. Use `>(.. "x")` to look ahead for **"x"**.

`.. %` *skip* *pat*
: Any text (except newlines) up to and including *pat*, skipping over instances
  of *skip* (e.g. `'"' ..%('\' .) '"'` opening quote, up to closing quote,
  skipping over backslash followed by a single character). A useful application
  of the `%` operator is to skip over newlines to perform multi-line matches,
  e.g. `pat1 ..%\n pat2`

`.. =` *only* *pat*
: Any number of repetitions of the pattern *only* up to and including *pat*
  (e.g. `"f" ..=abc "k"` matches the letter "f" followed by some alphabetic
  characters and then a "k", which would match "fork", but not "free kit") This
  is essentially a "non-greedy" version of `*`, and `.. pat` can be thought of
  as the special case of `..=. pat`

`<` *pat*
: Matches at the current position if *pat* matches immediately before the
  current position (lookbehind). **Note:** For fixed-length lookbehinds, this
  is quite efficient (e.g. `<(100 "x")`), however this can cause performance
  problems with variable-length lookbehinds (e.g. `<("x" 0-100"y")`). Also,
  patterns like `^`, `^^`, `$`, and `$$` that match against line/file edges
  will match against the edge of the lookbehind window, so they should
  generally be avoided in lookbehinds.

`>` *pat*
: Matches *pat*, but does not consume any input (lookahead).

`@` *name* `=` *pat*
: Capture the text that *pat* matches and call it *name*. Captures can be used in
  replacements, and `@`*name* matches the same text again.

`@=` *pat*
: Capture *pat* without a name. Replacements can use captures without names as
  `@1`, `@2`, etc.

`@` *name*
: Match the text of an earlier capture again (a backreference). For example,
  `` @my-word=word `( @my-word `) `` matches **"asdf(asdf)"** or
  **"baz(baz)"**, but not **"foo(baz)"**. The capture must be an earlier part of
  the same sequence, or of a sequence around it. A rule can't use captures from
  the pattern that invokes the rule, and that pattern can't use the rule's
  captures. If *name* is captured in a choice, every
  branch must capture it, e.g. `(@q="x" / @q="y") @q`. A backreference matches
  the original text, even if the capture contains replacements.

`foo`
: The named pattern whose name is **"foo"**. Pattern names come from
  definitions in patterns or grammar files. Pattern names may contain dashes
  (`-`), but not underscores (`_`), since the underscore is used to match
  whitespace. See the **GRAMMAR FILES** section for more info.

*pat* `=>` `"`*replacement*`"`
: Replace *pat* with *replacement*. Note: *replacement* should be a string
  (single or double quoted), and it may contain escape sequences (e.g. `\n` or
  `\u{e9}`) or references to captured values: `@0` (the whole of *pat*), `@1` (the first
  capture in *pat*), `@`*foo* (the capture named *foo* in *pat*), etc. Use
  `@{`*foo*`}` if there is text right after the name, and `\@` for a literal
  `@`. A capture that wasn't part of the match is empty. Captures inside other
  captures or inside rules can't be used, but a rule's own replacements can use
  the rule's captures. If a capture contains replacements, its text includes
  them. Use `""` as the replacement to delete *pat*. The `--replace` flag uses
  the same rules. For example, `@=word _ @rest=(*word % _) => "@rest:\n\t@1"`
  matches a word followed by whitespace, followed by a series of words and
  replaces it with the series of words, a colon, a newline, a tab, and then the
  first word.

*pat1* `~` *pat2*
: Matches when *pat1* matches and *pat2* can be found within the text of that
  match. (e.g. `comment ~ "TODO"` matches comments that contain **"TODO"**)

*pat1* `!~` *pat2*
: Matches when *pat1* matches, but *pat2* can not be found within the text of
  that match. (e.g. `comment !~ "IGNORE"` matches only comments that do not
  contain **"IGNORE"**)

  `~` and `!~` apply to a whole repetition, so `+digit ~ "5"` means
  `(+digit) ~ "5"`. The operators `!`, `<`, `>` and `@` apply to the result of
  `~` and `!~`, so `!word ~ "x"` means `!(word ~ "x")`. Multiple `~` and `!~`
  operators apply from left to right.

*name*`:` *pat1*; *pat2*
: Define *name* to mean *pat1* (pattern definition) inside the pattern *pat2*.
  For example, a recursive pattern can be defined and used like this:
  `paren-comment: "(*" ..%paren-comment "*)"; paren-comment`. The definition
  doesn't change the meaning of *name* inside rules that are defined elsewhere,
  such as rules in grammar files.

`#` *comment*
: A line comment, ignored by BP


# GRAMMAR FILES

**bp** allows loading extra grammar files, which define patterns which may be
used for matching. The **builtins** grammar file is loaded by default, and it
defines a few useful general-purpose patterns. For example, it defines the
**parens** rule, which matches pairs of matching parentheses, accounting for
nested inner parentheses:

```
bp 'my_func{parens}'
```

BP's builtin grammar file defines a few other commonly used patterns such as:

- `braces` (matching `{}` pairs), `brackets` (matching `[]` pairs),
  `anglebraces` (matching `<>` pairs)
- `string`: a single- or double-quote delimited string, including standard
  escape sequences
- `id` or `var`: an identifier (full UTF-8 support)
- `word`: similar to `id`/`var`, but can start with a number
- `letter`, `upper`, `lower`: any letter, an uppercase letter, or a lowercase
  letter of any alphabet, with any accents that are attached to it
- `emoji`: a whole emoji, even if it is made of several characters
- `Hex`, `hex`, `HEX`: a mixed-case, lowercase, or uppercase hex digit
- `digit`: a digit from 0-9
- `int`: one or more digits
- `number`: an int or floating point literal
- `esc`, `tab`, `nl`, `cr`, `crlf`, `lf`: Shorthand for escape sequences

Some sets of characters are built into **bp**. The sets don't need a grammar
file, and each one matches a single codepoint:

- `xid-start`: a letter or an underscore, which can start an identifier
- `xid-continue`: any character that can be in an identifier, like a digit
- `numeral`: a numeral of any script, like `٣` or `½`
- `punct`, `symbol`: a punctuation character, or a symbol like `$` or `+`
- `space`: a tab or a space of any width, but not a newline
- `unicode-letter`, `unicode-upper`, `unicode-lower`: a letter, but not any
  `unicode-mark` that follows it
- `unicode-mark`: an accent, a vowel sign or a zero-width joiner
- `unicode-emoji`: a character that is an emoji on its own
- `unicode-emoji-text`: a character like `❤` that is only an emoji if U+FE0F or a
  skin tone follows it

`--ignore-case` doesn't affect the sets. A grammar can replace a set, `nodent` or
`curdent` by defining a rule with the same name.

**bp** also comes with a few grammar files for common programming languages,
which may be loaded on demand. These grammar files are not comprehensive syntax
definitions, but only some common patterns. For example, the c++ grammar file
contains definitions for `//`-style line comments as well as `/*...*/`-style
block comments. Thus, you can find all comments with the word "TODO" with the
following command:

```
bp -g c++ '{comment ~ "TODO"}' *.cpp
```

All grammar files share their rules. If two grammar files define the same rule,
**bp** uses the definition from the file that was loaded last, even inside the
rules of earlier files. For example, the `__` rule in the **builtins** grammar
skips over comments, and each language's grammar file defines `comment`.


# ENVIRONMENT

`BP_GRAMMARS`
: The directory that contains the grammar files, including `builtins.bp`. If this
  variable is set, `bp` doesn't search the default directories. For example,
  `BP_GRAMMARS=./grammars bp -g lua '{comment}'` uses `./grammars/builtins.bp`
  and `./grammars/lua.bp`. If this variable isn't set, `bp` looks for a named
  grammar in `~/.config/bp/` and then in `share/bp/grammars/` under the
  installation prefix (e.g. `/usr/local`).


# EXAMPLES

Find files containing the literal string "foo.baz" (a string pattern):
```
ls | bp foo.baz
```

Find files ending with ".c" and print the name with the ".c" replaced with ".h":
```
ls | bp '.c{$}' -r '.h'
```

Find the word "foobar", followed by a pair of matching parentheses in the file
*my_file.py*:
```
bp 'foobar{parens}' my_file.py
```

Using the *html* grammar, find all *element*s matching the tag *a* in the file
*foo.html*:
```
bp -g html '{element ~ (^^"<a ")}' foo.html
```

