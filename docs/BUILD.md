# Hearth: how to build a module

Read `docs/DECISIONS.md`, then `pkg/wire/*.blood` and, for server work, `pkg/store/store.blood`. Those files are the contract. Do not change them. If a contract blocks you, say so in your report.

## Setup
- `export PATH=$HOME/.blood/toolchains/v0.0.25:$PATH`. UI builds also need `export BLOOD_CC=$PWD/tools/cc`.
- Run `tools/audio-libs.sh linux` before a direct `blood` build or test that includes `call`. `tools/build.sh` and `tools/check.sh` do this for you.
- Work only in your worktree and only in the files your task names. Other agents own the rest. Never edit `workspace.blood`, `package.lock` or another package. Need a dependency? Report it.
- Load the Blood skill files first: /home/ubuntu/.config/opencode/skills/blood/SKILL.md, references/language.md, references/traps.md. Matching source with examples: /tmp/opencode/blood-src-0.0.25 (read only). Working experiments: /tmp/opencode/hearth-r/NN, reports in docs/research. Never guess syntax.
- 16 cores are shared by about 25 agents. One build or test at a time, always `timeout 300`, always targeted: `blood test pkg/NAME`.
- Never use `sudo` and never change the machine: no firewall or network rules, system packages, services or files outside your worktree and your folder in /tmp/opencode. If a test seems to need that, put the behaviour in the test program (for example a proxy the client is pointed at) or report it as not proven.

## Code rules
- Write NO comments. The only exceptions are a `///` contract line on a public item when the signature cannot say it, and a short note with an external link for a bug in a dependency.
- Idiomatic Blood: `pub` for exports, `priv` for helpers, no redundant `std.` prefixes, `.Some(x)`, `for` over index loops, small functions, clear names, no abbreviations, no stutter with the namespace.
- Pure logic stays pure: pass time and randomness in, or use `needs`. Host access only through services.
- Never trap on outside input: no `v[i]`, `+` or slicing on untrusted values without a check. Return typed errors. Cap every size and count.
- No allocation per frame or per packet in media and render paths.
- Use `std.SecureMap` for keys an attacker controls.
- No dead code, no speculative options, no TODOs.
- Never pack statements or remove blank lines to lower a line count.

## Tests
- In `*_tests.blood` beside the code. Titles are sentences. Test behaviour through the public API: normal cases, limits, malformed input, and `verify.property` where a law exists. Use published vectors for crypto and codecs, and name the source in the test title.
- A test that cannot fail is worthless. Break the code once to see it fail.

## Finish
1. `blood test pkg/NAME`, `blood check`, `blood lint pkg/NAME` clean.
2. `git add` your files and `git commit -m "NAME: what it does"` on your branch. No push, no PR.
3. Reply in at most 150 words: public signatures that differ from the task, test count and result (paste the final line), what is NOT done or not verified, contract problems. Never claim something you did not run.

## Build times
Blood shares 16 job slots between all its processes on a machine (`/tmp/blood-jobserver-<uid>`). A build that starts while tests or other builds hold them runs one C compiler at a time: a cold window build then takes 108 s instead of 25 s, with the same processor time. Measure with `BLOOD_JOBSERVER=off`, and do not set it for ordinary agent work.
