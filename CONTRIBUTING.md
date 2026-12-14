# Contributing to WinZero

Read [the engineering guide](AGENT_GUIDE.md). Keep a focused change and add an ordinary and a failure-path test. When a defect has a small reproduction, record the old result and reuse the same input after the fix.

Use C++20 with UTF-8, strict warnings and scoped ownership. Avoid detached worker lifetimes and jumps between error paths. Keep optional dependencies outside the default startup path. Do not change global flags, signing state or a user's profile as part of a library test.

Update the CTest manifest when adding required tests. Run Release and Debug, including the negative controls. Check the actual binary size, imports and paired measurements. GUI and installer tests need the documented interactive and disposable environments. Record missing hardware or evidence explicitly. Keep credentials, private paths and personal test data out of reports.
