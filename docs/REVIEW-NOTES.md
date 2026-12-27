# Notes for reviewers

- `voice.mix` applies `tanh` to every sample, so a single quiet speaker is changed too. It should be linear below a knee near full scale.
- `pkg/text`: many redundant `u64` suffixes, and `scan` runs twice when both mention functions are called. One function returning both would do.
