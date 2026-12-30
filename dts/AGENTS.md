# Device bindings

Bindings describe a reusable hardware contract. Board-specific values belong
in the board tree.

- Use the existing vendor prefix and common bus schemas where available.
- Specify units, required properties and valid ranges. Keep compatible strings stable.
- Update all consumers when changing a binding, including simulated devices.

## Verification

Build boards that use the binding. Check generated nodes, defaults, disabled
instances and a rejected malformed property in a controlled test.

Review [Adding a driver](../docs/guides/adding-a-driver.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
