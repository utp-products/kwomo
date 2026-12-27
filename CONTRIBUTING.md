# Helping with kWomo

Thank you for wanting to. You don't have to write code: trying kWomo on a system we don't have, or telling us it skipped, helps too.

## Tell us something

[Open an issue](https://github.com/utp-products/kwomo/issues/new/choose). There's a form for something wrong, one for asking for your
system, and one for ideas.

Please don't attach music unless it's yours to share. What kind of file it is usually tells us enough. If only one file does it, a short
one you made yourself that does the same thing is best.

**If it's a security problem,** please don't open an issue. Use **Report a vulnerability** on the repository's
[Security page](https://github.com/utp-products/kwomo/security), which only we can see.

## Make something

- **[A skin](skins/README.md)** is one text file, and the easiest place to start.
- **[A module](modules/README.md)** can be in any language. It can live in a repository of your own; it doesn't have to come with kWomo.
- **A change to kWomo itself:** for anything bigger than a small fix, open an issue first, so nobody spends a weekend on something that
  turns out to belong in a module.

## Pull requests

Open them here on GitHub. This repository is a copy of one we keep elsewhere, so we add your change there and it comes back here. Yours
will say **Closed** instead of **Merged**, but your commits keep your name.

Before you send one:

- Run the tests: `ctest --test-dir build`. If you fixed something, add a test for it if you can.
- Keep it to one thing.
- Only send what's yours to give. kWomo is under the [MIT licence](LICENSE), and what you add will be too.
