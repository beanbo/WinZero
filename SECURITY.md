# Security and trust

Report a security concern privately through the repository's private vulnerability reporting channel if available. Otherwise ask the maintainer for a private channel without disclosing sensitive details. Include the affected commit, Windows version, expected behavior, observed result and a minimal sanitized test. Do not publish personal documents, tokens or access codes.

Showcase starts on loopback. LAN sharing is explicit and unencrypted. Authorize mutations separately from browser-origin checks. Never expose a private data directory as a static mount. Keep the product installation and plugin directories writable only by trusted principals.

Downloads are for manual review. SHA-256 compares bytes with a named digest. Automatic execution remains disabled pending an independent trust root, expected publisher, product/channel binding and a revocation and key-rotation policy. Do not downgrade transport security or treat a checksum from the same feed as publisher identity.

A suspected data-loss, access-control or shutdown failure stops release qualification. Keep a recoverable previous installation and a separate profile backup. Review [the recovery procedure](docs/release.md) before resuming distribution.
