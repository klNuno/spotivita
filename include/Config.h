#pragma once

// Names and files
#define DEVICE_NAME           "Spotivita"
#define CREDENTIALS_FILE_NAME "ux0:data/cspot/authBlob.json"
#define CONFIG_FILE_NAME      "ux0:data/cspot/config.json"

// CA bundle shipped in the VPK (app0:). Every HTTPS call checks Spotify's
// certificates against it, which needs a correct clock on the Vita.
#define TLS_CA_BUNDLE         "app0:cacert.pem"

// Spotify client the app speaks as: login5 tokens and the spotify.com/pair
// code login both use it.
#define CLIENT_ID_ANDROID     "65b708073fc0480ea92a077233ca87bd"
#define USER_AGENT            "Spotify/8.6.84 iOS/15.1 (iPhone11,8)"

// The spotify.com/pair token only logs in to the access point, which wants
// "streaming"; everything else runs on login5 tokens from the stored
// credentials the AP returns.
#define PAIRING_SCOPE         "streaming"

// This install's Spotify device id (src/DeviceId.cpp), set at boot.
const char *spotivita_device_id();
#define DEVICE_ID             spotivita_device_id()
