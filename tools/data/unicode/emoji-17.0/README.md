# Unicode emoji data, version 17.0

The inputs of `tools/gen_emoji_table.py`, which generates
`gui/text/emoji_table.c`, the table the text normalizer segments emoji
sequences with (see [text and fonts](../../../../docs/architecture/text-fonts.md#emoji)).

| File | Source |
| --- | --- |
| `emoji-sequences.txt` | <https://www.unicode.org/Public/17.0.0/emoji/emoji-sequences.txt> |
| `emoji-zwj-sequences.txt` | <https://www.unicode.org/Public/17.0.0/emoji/emoji-zwj-sequences.txt> |
| `LICENSE` | <https://www.unicode.org/license.txt> (Unicode License v3) |

Both data files are UTS #51 data for Unicode Emoji 17.0, unchanged. The
files are distributed under the Unicode License in `LICENSE`.

To move to another version, add a directory `emoji-<version>/` with the same
three files, change `VERSION` in `tools/gen_emoji_table.py`, run the script
and update the version the text tests expect (`tests/text/test_emoji.c`).
The private code point of each sequence is stable only within one version.
`python3 -I tools/check/check.py` reports a table that does not match its
inputs.
