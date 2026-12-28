# Hearth

- Before changing code, read [CODING_STANDARDS.md](CODING_STANDARDS.md).
- Before changing encryption, the protocol, storage, voice or a limit, read [docs/DECISIONS.md](docs/DECISIONS.md). It records why each rule exists. Update it when a decision changes.
- Before building, testing or profiling, read [docs/BUILD.md](docs/BUILD.md). Several agents share this machine.
- Before reporting code as done, run `tools/check.sh`. It is the same check as CI.
- A push to `main` updates the live server once CI passes. Work on a branch unless the user asks for `main`.
