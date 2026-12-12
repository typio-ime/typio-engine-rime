# Getting Started with typio-engine-rime

1. Follow the [build instructions](../../README.md) in a fresh checkout.
2. Run `typio-engine-check ./typio-engine-rime.toml --model-dir tests/schema` from the checkout. The protocol and resource checks should pass.
3. Start Typio with `--engine-dir "$PWD"` and select the Rime keyboard.
4. Select your installed schema, type a syllable in a text field, and choose a candidate. Check the [schema setting](../reference/rime-config.md) if the wrong dictionary opens.
