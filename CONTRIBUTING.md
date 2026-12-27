# Helping with kWomo

Thank you for wanting to. You don't have to write code: trying kWomo on a system we don't have, or telling us it skipped, helps too.

## Tell us something

[Open an issue](https://github.com/utp-products/kwomo/issues/new/choose). It's a note to us that other people can read too. You'll need a
free GitHub account, and it doesn't have to be polished. There's a form for something wrong, one for asking for your system, one for
ideas, and one for sharing a skin or module.

**Closed doesn't always mean no.** We work on kWomo somewhere else and copy it here, so we may close an issue once it's been dealt
with there. We'll leave a note saying what happened.

Please don't attach music unless it's yours to share. Usually it's enough to tell us what kind of file it was. If only one file causes
the trouble, the best thing to send is a short one you made yourself that does the same.

**If it's a security problem,** please don't open an issue. Go to the repository's
[Security page](https://github.com/utp-products/kwomo/security) and choose **Report a vulnerability**. That comes to us privately.

## Make something

We keep a [list of skins and modules](SKINS-AND-MODULES.md), vetted and not vetted.

- **[A skin](skins/README.md)** is one text file, and the easiest place to start.
- **[A module](modules/README.md)** can be in any language. It can live in a repository of your own; it doesn't have to come with kWomo.
- **A change to kWomo itself:** for anything bigger than a small fix, open an issue first, so nobody spends a weekend on something that
  turns out to belong in a module.

## Pull requests

Open them here on GitHub. This repository is a copy of one we keep elsewhere, where the work happens, so we don't use GitHub's Merge
button. If we take your change, we add it there and it comes back here, with your name still on your commits.

**Closed doesn't mean no.** A change we took may say **Closed** instead of **Merged**. We'll leave a comment saying whether we took
it.

Until a change is part of kWomo, we haven't vetted it. Please don't run code from a pull request unless you trust it.

Before you send one:

- Run the tests: `ctest --test-dir build`. If you fixed something, add a test for it if you can.
- Keep it to one thing.
- Only send what's yours to give. kWomo is under the [MIT licence](LICENSE), and what you add will be too.
