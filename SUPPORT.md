# What's supported

Supported means I stand behind that package: I test on my own hardware where I can before publishing, and if kWomo breaks there, I will fix it. If it's in the table below, it's covered by this. If it's not in the table, ask me and if I can I will consider adding it to the table provided it fits within time and hardware constraints.

| System | What you get |
|---|---|
| Debian 13, amd64 | A `.deb` |
| Ubuntu 26.04, amd64 | A `.deb` |
| FreeBSD 15.2, amd64 | A `.pkg` |
| Windows 11, x64 | An installer and a zip |

## FreeBSD

The package is built and tested on FreeBSD 15.2.

- **Other FreeBSD 15 releases.** The package may install and run, but it isn't tested there.
- **FreeBSD 14.** No package. It would need a build of its own. If you want one, ask.
- **A newer FreeBSD.** The package moves up when I've built and run kWomo on it. A release is never listed here before then.
- **Ports.** kWomo isn't in the ports tree yet. It's on the [roadmap](ROADMAP.md).

## Other systems

kWomo is written to run on the other BSDs and Haiku, but nobody has tried it there. Building from source is welcome, and so is
hearing how it went.

## Something broke, or you want your system added

[Tell me](https://github.com/utp-products/kwomo/issues/new/choose). Say which system and version you run, and what
**About kWomo** says.
