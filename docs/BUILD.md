# Building Hearth on a shared machine

Several agents build and test here at the same time. The [README](../README.md#try-it) has the toolchain setup and [CODING_STANDARDS.md](../CODING_STANDARDS.md) the code and test rules.

Run `tools/audio-libs.sh linux` before a direct `blood` build or test that includes `call`. `tools/build.sh` and `tools/check.sh` do this for you.

## Share the machine

- Work in your own git worktree, and keep scratch files in your own folder under `/tmp/opencode`.
- Run one build or test at a time, with a time limit and a target: `timeout 300 blood test pkg/NAME`. Save `tools/check.sh` for the end.
- Leave the machine as it is: no `sudo`, firewall or network rules, system packages or services. If a test needs one of those, build the behaviour into the test program, for example a proxy the client connects to, or report it as not proven.
- Blood shares 16 job slots between all its processes (`/tmp/blood-jobserver-<uid>`). A build that starts while others hold them runs one C compiler at a time, so a cold window build takes 108 s instead of 25 s with the same processor time. Set `BLOOD_JOBSERVER=off` only to measure build times.

## Look up Blood instead of guessing

Load the `blood` skill with its `references/language.md` and `references/traps.md`. [docs/research](research) has the experiments behind Hearth's design.

## Rules the coding standards leave out

- Remove dead code, speculative options and TODOs.
- Keep one statement per line and blank lines between functions. Never pack code to lower a line count.
- Test crypto and codecs against published vectors, and name the source in the test title.
- Keep `workspace.blood`, `package.lock` and the contracts in `pkg/wire` and `pkg/store` unchanged unless your task calls for it. Report a contract that blocks you.
