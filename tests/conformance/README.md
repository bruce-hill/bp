# BP conformance suite

These JSON files describe how BP patterns match. Any implementation of BP can load the files
and check its own results. The cases only cover the pattern language. The command line
program has its own tests in `tests/*.sh`.

To check the C implementation, run `make test-conformance`. This command needs Python 3.

## Format

Each file has the format {description, cases}. A case has these inputs:

| Key | Meaning |
|---|---|
| `name` | The case's name. Names are unique across all of the files. |
| `description` | Optional. It explains behavior that might be surprising. |
| `features` | Optional. It lists the optional features that the case needs. |
| `pattern` | The pattern to search for, in BP's pattern syntax. |
| `string_pattern` | Literal text with patterns in braces, like `foo{"x" / "y"}`. A case has either `pattern` or `string_pattern`. |
| `replacement` | Optional. This text replaces each match. It works like the text after `=>`, but it isn't quoted. |
| `text` | The text to search. |
| `ignore_case` | Optional. If it is true, the search ignores the case of all letters, including non-ASCII letters. It compares one character at a time, so "ß" matches "ẞ" but not "ss". |
| `grammars` | Optional. It lists the sources of grammar files to load, in order. |

A case has either `error` or `matches` as its expected result:

| Key | Meaning |
|---|---|
| `error` | This is always true. The implementation must report an error instead of a result. |
| `matches` | Every match in the text, in order. The format of a match is {start, end, text, captures}. |
| `output` | The whole text after replacements. Only cases with replacements have this key. |

- `start` and `end` are byte offsets into the UTF-8 text. The first offset is 0, and `end` is
  after the last byte. If your language uses other string offsets, convert them or compare
  `text` instead.
- `captures` lists the captures that a replacement for the match can use. The format of a
  capture is {name, start, end, text}. Captures without names don't have a `name`. A match
  without captures doesn't have `captures`. Captures inside rules or other captures are
  private, so they aren't listed.
- If a text isn't valid UTF-8, its key ends with `_hex` and its value is in hexadecimal. For
  example, `text_hex` replaces `text`.
- An implementation can report an error when it compiles the pattern or when it matches the
  text. The wording of errors isn't part of the suite.

After a match, the search continues from the end of the match. After an empty match, the
search continues from the next character.

## Features

A small implementation can skip the cases that need features it doesn't have:

| Feature | Meaning |
|---|---|
| `builtins` | The case uses rules from `grammars/builtins.bp`. Load that file before `grammars`. |
| `bytes` | The case matches parts of characters, or text that isn't valid UTF-8. |
| `curdent` | The case uses the built-in name `curdent`. |
| `left-recursion` | The case has a rule that invokes itself without consuming any text first. |
| `lookbehind` | The case uses `<`. |
| `unicode-sets` | The case uses sets of characters that are built into BP, like `unicode-letter`. The man page lists them. A set is used if no rule has the same name. |

## Adding cases

1. Add a case with its inputs to one of the JSON files. Leave out the expected result.
2. Run `make conformance-update` to fill in the results from the C implementation.
3. Check the results with `git diff`. The command records whatever BP does, even if it's a bug.
