# licenses and credits

every outside thing this project uses, and what its license asks of us. add to it in the same change that adds the thing. last checked 2026-12-31. this is our own reading, not legal advice.

## our own code

the short version is in `LICENSE`.

| what | license | why |
|---|---|---|
| `core/net.c`, `core/call.c`, `core/call.h`, `core/jingle.c`, `core/jingle.h`, `core/rtc.c`, `core/rtc.h`, `core/jitter.c`, `core/jitter.h`, `core/srtp.c`, `core/srtp.h`, `core/stun.c`, `core/stun.h`, `core/share.c`, `core/share.h`, `core/sound.c`, `core/sound.h`, `core/file.c`, `core/file.h`, `core/xmpp.c`, `core/store.c`, `core/main.c`, `core/classic.c`, `core/classic.h`, `core/screen.c`, `core/screen.h`, `core/photo.c`, `core/photo.h`, `core/picture.c`, `core/picture.h`, `core/text.c`, `core/text.h`, `screen/`, `install.sh`, `get.sh` | gpl-3.0-or-later | our choice |
| `core/omemo.c`, `core/omemo.h` | agpl-3.0-only | written by closely following resonchat's go code, see below |
| the finished program | agpl-3.0-only in practice | it has agpl-3.0-only code built in. gpl version 3 section 13 allows mixing the two |

anyone who gets the program must be able to get the full source, including the exact version of the encryption library.

## built into the program

| what | version | license | copyright |
|---|---|---|---|
| libsignal, monocles' version (`rust/protocol`, `core`, `crypto`, `debug`) | see below | agpl-3.0-only | 2020-2026 signal messenger, llc, with changes by monocles |
| omemo layer and c interface (`rust/bridge/omemo`, `go/rust`) | see below | agpl-3.0-only | 2026 resonchat contributors |
| spqr (sparse post quantum ratchet) | 1.7.0 | agpl-3.0-only | signal messenger, llc |
| hpke-rs, hpke-rs-crypto | 0.7.0 | mpl-2.0 | franziskus kiefer and contributors |
| picomemo (`core/picomemo/`), normal omemo 0.3 and omemo 2, copied without changes | 1.3.2, <https://github.com/mierenhoop/picomemo> commit `f678f05b42f864918469fc9b519e56974c6c7bf7` | isc, text in `core/picomemo/LICENSE` | 2024-2026 mierenhoop |
| hacl* (`core/picomemo/hacl.c`, comes with picomemo) | same | mit and apache-2.0, texts in the file and in `licenses/` | inria, cmu, microsoft corporation, hacl* contributors |
| rust's standard library, also in the screen | 1.99.1 | mit or apache-2.0 | the rust project contributors |
| 129 other rust packages | `licenses/rust-packages.txt` | mit, apache-2.0, bsd, unlicense, unicode-3.0 | listed there |

## built into the screen

a program of its own, `clove-screen`, that the core starts. it talks to the core in lines of text.

| what | version | license | copyright |
|---|---|---|---|
| ratatui, as ratatui-core, ratatui-crossterm, ratatui-widgets | 0.1.2, 0.1.2, 0.3.2 | mit | texts in `licenses/screen-packages.txt` |
| unicode-width | 0.2.2 | mit or apache-2.0 | same |
| image, with png, zune-jpeg and image-webp, opens pictures | 0.25.10 | mit or apache-2.0 | same |
| the english word list of bip 39 (`screen/src/words.txt`), unchanged, for reading fingerprints aloud | <https://github.com/bitcoin/bips>, sha256 `2f5eed53a4727b4bf8880d8f3f199efc90e58503646d9ff8eff3a2ed3b24dbda` | mit, text in `licenses/words.txt` | 2013-2016 pavol rusnak, bip 39 by marek palatinus, pavol rusnak, aaron voisine and sean bowe |
| the other rust packages they need | pinned in `screen/Cargo.lock` | mit, apache-2.0, zlib, bsl-1.0, unicode-3.0 | same |

encryption library source: <https://github.com/resonchat-org/pq-omemo-2>, commit `dde773cf8d663e69f7de0bf2cfda9c534fd113cb`, built without changes. it is resonchat's fork of <https://codeberg.org/monocles/pq-omemo-2>, compared with commit `a06359b299fa9b94281fa1beebd3465664cc93d1`. itself based on signal's <https://github.com/signalapp/libsignal>.

## used from the system, not shipped by us

| what | version here | license | copyright |
|---|---|---|---|
| openssl | 3.5.10 | apache-2.0 | 1998-2026 the openssl project authors, 1995-1998 eric a. young, tim j. hudson |
| expat | 2.11.0 | mit | 1998-2000 thai open source software center ltd and clark cooper, 2001-2025 expat maintainers |
| opus | 1.5.2 | bsd-3-clause | 2001-2023 xiph.org, skype limited, octasic, jean-marc valin and contributors |
| libpulse, libpulse-simple | 17.0 | lgpl-2.1-or-later | the pulseaudio contributors. link to it, never build it in |
| ueberzugpp, started as its own program to draw pictures over the terminal, optional | 2.9.11 | gpl-3.0-or-later | 2023 justkidding and contributors |
| ffmpeg, started as its own program to play music, and to record, shrink and open a shared screen, optional | whatever is installed | lgpl-2.1-or-later or gpl-2.0-or-later, depends on how it was built | the ffmpeg developers |
| mpv, started as its own program, shows the screen somebody shares, optional | whatever is installed | gpl-2.0-or-later or lgpl-2.1-or-later, depends on how it was built | the mpv developers |
| xprop, started as its own program, lists the windows you can show, optional | whatever is installed | mit | the x.org foundation and others |
| notify-send from libnotify, started as its own program for popups, optional | whatever is installed | lgpl-2.1-or-later | the libnotify developers |
| paplay, part of pulseaudio, the same, optional | whatever is installed | lgpl-2.1-or-later | the pulseaudio contributors |

the pictures in `docs/` show letters of liberation mono and noto color emoji, both under the sil open font license 1.1.

if we ever ship these inside a download, their license texts have to go with it.

## code we followed closely

| what | license | where it shows |
|---|---|---|
| resonchat's go binding, `go/*.go`, same commit as above, 2026 resonchat contributors | agpl-3.0-only | `core/omemo.c` is c, but the order of checks, the session rules and the message format handling follow it. so we treat it as a derived work |

## ideas only, no code copied

| what | license | idea |
|---|---|---|
| dino, `0084_user_avatars` | gpl-3.0-or-later | how to publish, fetch and check profile pictures |
| dino, `0198_stream_management` | gpl-3.0-or-later | using the server's count after a failed resume to know what to resend |
| dino, `0353_jingle_message_initiation` | gpl-3.0-or-later | the order of a call: ring, answer, tell your other devices |
| baresip, `modules/opus`, `modules/pulse`, `src/jbuf.c` | bsd-3-clause | filling gaps from the next packet, sound buffer sizes, waiting a little for late packets |
| re, `src/stun` | bsd-3-clause | checking our own way of asking for the public address |
| i2pd 2.59.0, `Garlic.cpp`, `Datagram.cpp` | bsd-3-clause | read to find why packets were dropped |
| monocles chat, `MessageParser.java` | agpl-3.0 | how the timer for disappearing messages is changed and turned off, when to believe that a message was deleted |
| conversations, cheogram, monal, dino, converse.js and movim, their code for calls | gpl-3.0, gpl-3.0, bsd-2-clause, gpl-3.0-or-later, mpl-2.0, agpl-3.0 | read to find out what they send and expect in a call, and how they prove its keys with omemo |
| libjuice 1.7.7, libdatachannel, re 4.14.0, libsrtp | mpl-2.0, mpl-2.0, bsd-3-clause, bsd-3-clause | read for comparison before we wrote our own connection for calls |
| dino, `call_widget.vala`, `call_window` | gpl-3.0-or-later | which states a call has on the screen, and that a missed call stays in the chat |
| toxic, `audio_call.c`, `help.c` | gpl-3.0 | choosing the sound devices and turning off the microphone in a terminal |
| concord 2.2.2, its readme, <https://docs.rs/crate/concord> | gpl-3.0-only | a menu that shows what you can do, keys for the microphone and leaving a call |
| nchat, endcord, iamb, gurk, weechat, omtalk, their readmes | see each project | which features and settings a chat screen should have: reactions, pictures as coloured blocks, own keys, two chats side by side |
| kage, `call/`, <https://github.com/jim-ww/kage> | gpl-3.0-only | recording a screen with a program of its own and showing it in mpv |
| why2, <https://github.com/ENGO150/WHY2> | gpl-3.0 | leaving out a picture before it is made smaller when the connection is full |
| limoni-voice, <https://github.com/thebanri/limoni-voice> | agpl-3.0 | recording one window with ffmpeg on x11, asking again for lost pieces |
| bbr, <https://datatracker.ietf.org/doc/draft-ietf-ccwg-bbr/> | ietf draft, no code used | deciding from the speed that arrives and the shortest way how much may be on its way, instead of slowing down for every lost packet |
| webrtc, `libvpx_vp8_encoder.cc`, <https://webrtc.googlesource.com/src> | bsd-3-clause | a limit for the size of the first picture |
| uncord, <https://github.com/owainxyz/uncord>, stoat-tui, <https://github.com/Rutytoi220/stoat-tui> | mit | read for comparison, how they share a screen |
| omtalk, its screenshot, <https://github.com/gAlleb/omtalk> | gpl-3.0 | how the screen is laid out, and its colours |
| simplex chat, its app store page and release notes | agpl-3.0 | the ideas of a second passphrase that deletes everything, and of a timer for new chats. no code was read |
| ejabberd, `mod_block_strangers.erl`, `mod_roster.erl`, `ejabberd_captcha.erl`, `mod_register.erl` | gpl-2.0-or-later | read to find when a server throws away messages from people who are not contacts, and how it asks for a captcha |
| profanity, `connection.c` | gpl-3.0-or-later | read for comparison |
| conversations, <https://gultsch.de/trust.html>, and how gajim, dino, monal and profanity do it | see each project | somebody new gets messages before they are verified, and only verified devices do after the first one is |
| conversations, monal, gajim, dino and monocles chat, how they write and read links with fingerprints | see each project | the format of the link from `/address` and what `/open` takes |
| converse.js 14.0.0, its omemo and vcard plugins, <https://conversejs.org> | mpl-2.0 | read to find why its messages were not shown. one message with a copy for each kind of omemo, and which fields a profile has |
| picomemo example client, 2024 mierenhoop | isc | read for comparison |
| ueberzugpp 2.9.11, `x11.cpp` | gpl-3.0-or-later | read to find why small pictures stayed black |

## specs we follow

| what | author |
|---|---|
| proto-xep omemo-pqxdh 0.0.16, from <https://codeberg.org/monocles/monocles_chat> | arne-brün vogelsang |
| xeps 0030, 0045, 0054, 0060, 0066, 0077, 0084, 0115, 0147, 0158, 0163, 0166, 0167, 0172, 0176, 0184, 0191, 0198, 0199, 0203, 0215, 0221, 0231, 0249, 0280, 0308, 0313, 0320, 0333, 0334, 0338, 0353, 0359, 0363, 0368, 0380, 0384, 0410, 0420, 0424, 0428, 0440, 0444, 0446, 0454, 0461, 0466 | xmpp standards foundation, <https://xmpp.org/extensions/> |
| concord, <https://github.com/chojs23/concord>: a face next to each message and few frames. no code was used | chojs23 |
| kitty's graphics protocol, <https://sw.kovidgoyal.net/kitty/graphics-protocol/> | kovid goyal |
| sixel graphics, from the vt330/vt340 programmer reference | digital equipment corporation |
| exif 2.3 (only which way up a photo goes), jpeg, png, webp container | cipa and jeita, itu, w3c, google |
| tor's socks extensions: a name and password of its own for each way through tor | the tor project |
| rfcs 1928, 1929, 2782, 5122, 5389, 5802, 5929, 6120, 6121, 7301, 7677, 9266 | ietf |
| for calls: rfcs 3550, 3711, 5761, 5763, 5764, 5769, 6716, 7587, 7675, 7983, 8122, 8445, 8489, 8656, 8839 | ietf |
| omemo encrypted keys of a call, <http://gultsch.de/xmpp/drafts/omemo/dlts-srtp-verification> | daniel gultsch |
| padmé padding, as described in the monocles spec | its authors, see the spec |

don't copy from kage or axc (gpl-3.0-only) into the gpl-3.0-or-later files.

## open points

- 21 of the rust packages ship without a license file. their license is known from their package info, and the full texts are in `licenses/`.
