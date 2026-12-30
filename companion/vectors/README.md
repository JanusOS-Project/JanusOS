# Conformance vectors

Made by [`tools/companion/vectors.py`](../../tools/companion/vectors.py) with the
[reference implementation](../../tools/companion/jcp.py). Do not edit the JSON
files: change the tool, run it, and run it with `--check` before a commit.
Bytes are in hexadecimal.

`packets.json`, `receive`: give a new receiver, whose `window`, `max_message` and
`next` expected number are as stated, the `packets` one after the other. It
delivers `messages`, returns each of `credits` after the packet whose index is
`after`, provided that it is done with a message as soon as it has it, and
closes with the reason `close` at the last packet if that is not null.
`received X` means that the other side closed with X.

`packets.json`, `send`: `queue` the messages with a sender that has sent nothing yet.
The first step has the `packets` it sends at once. Each later step gives it a
`credit` and has those it sends then. `close` is the reason with which the last
credit ends the session, or null.

`messages.json`, `messages`: a whole message, its header's fields, the name of the
payload's schema and its value in protobuf's JSON form. Decoding `hex` must give
the value. Encoding the value must give a payload that decodes to the same; the
order of the fields may differ.

`messages.json`, `odd_payloads`: payloads that an encoder of this version does not
make. `payload` is what a receiver takes them for. If it is null, a request with
this payload gets `INVALID`.

`features.json`, `features`: the table of
[features](../../docs/architecture/companion-protocol.md#features), by its columns: a
name, and the `service`, the lowest `version` of it and the bits in `features` that it
takes.

`features.json`, `hellos`: a phone's Hello as a whole message with the request's number 1,
its value as above, and in `features` the names of all the features that a watch has of
this phone. The first one is what the app 0.0.1 sends. A later version of the protocol
adds to both and changes nothing that is there: a new feature is in the list of an
example only where its service is.
