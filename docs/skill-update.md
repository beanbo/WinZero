# Updating a local WinZero skill

This is an optional owner operation outside the SDK. Keep personal paths and defaults out of the public templates.

1. Locate the local winzero skill and save a copy before editing it.
2. Replace the old global CRT setup and floating Git reference with the profile and consumption choices in [recipes](recipes.md).
3. State that command delivery can be rejected, readiness requires MarkReady, and manual updates never automatically launch a downloaded installer. Include the hidden-start protocol.
4. Run both generated consumer builds, test a real action and verify the size gates. Update any local measurement examples with the machine and exact revision used.
