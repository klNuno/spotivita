# Spotify sign-in

Spotivita implements the OAuth device flow (RFC 8628). The client ID and
endpoints match the [VitaSpotify pairing implementation](https://github.com/ohquebacan/vitaspotify).
Its [MIT notice](Pairing-MIT.txt) is included in the VPK. Spotivita requests
the streaming scope. It exchanges the short-lived token for reusable session
credentials at the Spotify access point.

The Zeroconf patch starts from the pinned GPL-3.0-or-later cspot source. It
adds a Vita mDNS responder, a per-install device ID and checks on incoming
addUser requests.
