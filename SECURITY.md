# Security

PRISM is a language, a renderer and a terminal UI. It has no network code
except the updater, it writes only where you tell it to write, and it links
nothing. That leaves two things worth writing down: how the updater is trusted,
and how to report a problem.

## Reporting a problem

Open an issue at <https://github.com/hacvilke/prism/issues> — for anything that
looks exploitable, say so in the title and keep the details in the issue rather
than posting a working exploit against someone else's machine. There is no bug
bounty and no security team; this is a small project and it will be answered by
the person who wrote it.

## What `prism update` trusts

Honest version, because "self-updating binary" and "supply chain" belong in the
same sentence:

* **Transport is HTTPS to github.com and api.github.com only.** No plaintext, no
  mirrors, no redirects to arbitrary hosts (the download follows GitHub's own
  redirect to the release-assets CDN).
* **The download is verified, not signed.** Two checks: the file must begin
  with PE/ELF/Mach-O magic and be at least 16 kB (catches an HTML error page or
  a captive-portal login saved as `prism.exe`), and its SHA-256 must match the
  hash for that file name in the release's `SHA256SUMS` asset (catches a
  truncated or corrupted download). Neither proves the bytes came from this
  project: the checksum travels the same route as the binary. A compromised
  GitHub account or a hijacked release could ship a hostile binary, exactly as
  it could for any project that publishes downloads — see the last paragraph.
* **URLs from the network are never handed to a shell unfiltered.**
  `browser_download_url` must start with `https://` and contain only
  `[A-Za-z0-9._~:/?&=%,+-#]` before it is used.
* **Nothing outside the executable is modified.** The new file is written next to
  the old one, renamed into place, and the previous binary is kept as `.old`.
  Your programs, renders and settings are not part of the transaction.
* **Installing is not automatic.** Checking is (once a day, in the background).
  Installing happens when you run `prism update` or press `U`, or when you
  explicitly opt in with `PRISM_AUTO_UPDATE=1`.
* `PRISM_NO_UPDATE=1` disables all of it, including the version check.

If you need reproducible, verifiable builds today, build from source:

```
git clone https://github.com/hacvilke/prism
cd prism/native && make check && make
```

`make check` runs the pipeline assertions, the key-mapping tests, the
self-update tests, the pty session and the frame-layout checks. The release
workflow runs the same suite on every tagged commit before it uploads anything.

**Not done yet, and worth doing:** signing releases (minisign or cosign) and
having the updater verify the signature before the rename. Tracked in
[issues](https://github.com/hacvilke/prism/issues); until then, the honest claim
is "HTTPS plus a header check plus a backup", not "verifiable provenance".
