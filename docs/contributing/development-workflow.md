# From a BoBoOS change to a pull request

1. Start a focused branch from `main` in the BoBoOS firmware repository. For a new feature, explain the user problem before starting a broad refactor. App-only changes can usually stay in `app-sdk/`.
2. Implement and test the change. Run `./bin/clang-format-fix -g` for unstaged C/C++ changes (clang-format 21), the relevant [host tests](../../test/README), and the appropriate [board builds](getting-started.md). List what remains untested.
3. Open the PR against `main` here. Use a semantic title, for example `fix: keep the current book open after sleep`. Include the affected boards, verification steps and any memory or flash impact. Update [NOTICE](../../NOTICE.md) if adding third-party code or assets.

For the full review checklist and reporting channels, see [CONTRIBUTING](../../CONTRIBUTING.md).
