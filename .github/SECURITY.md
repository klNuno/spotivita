# Security

## Report a problem

Use [a private report](https://github.com/klNuno/spotivita/security/advisories/new)
rather than an issue. Only the latest release gets fixes.

## What Spotivita touches

- `ux0:data/cspot/authBlob.json` opens your Spotify account without a password.
  It is not encrypted: whoever holds the memory card holds it. A way to read it
  from elsewhere, or to find it in the log, is worth a report. A crash dump
  (`psp2core-*.psp2dmp`) can hold it too, so never post one.
- It talks to Spotify, and to GitHub when you open Settings, to know the latest
  version. Every HTTPS connection checks the certificate and the name of the
  server. A way around that check is worth a report.
- Started without an account, it answers on the local network until it closes, so
  that a phone can find it and hand it one. A device there that crashes it, or
  that reads the account another one sends, is worth a report.
- It decodes sound, pictures and text that come from the network. A file that
  makes it write outside its memory is worth a report.
- A development build takes commands and files from anyone on the network. Use
  it only at home. Releases do not contain that part: finding it in one is worth
  a report.

## If you lost the console or its card

Sign out everywhere from [your account page](https://www.spotify.com/account/)
and change your password.
