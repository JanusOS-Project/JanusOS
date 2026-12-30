# Vectors of the link's session

`session.json` has inputs and results for everybody who speaks the
[link's session](../../docs/architecture/link-session.md): the firmware
([`tests/dfu/`](../../tests/dfu/)), a web page, an app. Made by
[`tools/link/vectors.py`](../../tools/link/vectors.py) with the
[reference implementation](../../tools/link/session.py). Do not edit it: change
the tool, run it, and run it with `--check` before a commit. The keys and nonces
in it are public and must not be used anywhere else.

Bytes are in hexadecimal. A `message` is a whole one, with its id and length. A
private key is the 32 bytes of the number, big-endian. Web Crypto imports one as
a JWK, with X and Y from the public key, which is there as well.

| List | What to do |
| --- | --- |
| `pair` | One pairing. `pair` is the body of PAIR, the client's public key from byte 2 on. From the two private keys, or one and the other's public key, and the nonces come `secret` (Z), `commitment`, `transcript` (T), `number`, `key` (K), `id`, `proof`, and the sending keys `to_watch` and `to_client` |
| `resume` | A resumption: from `key` and the nonces come `id`, `proof`, `to_watch` and `to_client` |
| `seal` | `message` sealed under the sending key `key` with the number `sequence` gives `sealed`, and that in frames of at most `mtu` bytes gives `frames` |
| `receive` | A new receiver with the sending key `key` gets each of `sealed` in turn. It takes the message in the same place of `taken`, or refuses it if that is null. `ends` is whether it then ends the connection |
| `frames` | A new receiver of frames gets each of `frames` in turn. In the same place of `whole` is what came together with this frame, its `category` and `bytes`, or null |
| `keys_refused` | A `public` key neither side may use |
| `answers_refused`, `pair` | `client_random` is the client's private key and nonce. The bodies `pair_reply` and `pair_number` come back. The client must stop without showing a number |
| `answers_refused`, `resume` | `client_random` is the client's nonce, `key` its K. After `resume_reply` the client must stop, and keep K |
| `connections` | Whole connections, frame by frame |

A connection has the `mtu` of its frames, the `key` the client has kept or null, and what each side
draws at random, in the order of use: `client_random` and `watch_random`, private
key and nonce for a pairing, the nonce for a resumption. Each of `steps` is
either something one side sends, `from` "client" or "watch", with the `message`, whether it is
`sealed`, and its `frames`, or what the watch's `user` does with the question: "allows",
"refuses", or "does nothing" until the time is over. A client that is given these random values and the
watch's frames sends exactly the client's frames, and the other way around.
The watch in them is a JanusOS whose DEVICE_INFO_RSP has only a
model, a version and the flag of the session, and whose REBOOT_RSP is 0 once it is trusted.
