<p align="center"><img src="docs/logo.svg" width="96" alt=""></p>
<h1 align="center">clove</h1>
<p align="center">a chat app that lives in your terminal. encrypted messages and voice calls, over i2p or the normal internet.</p>

![a chat in clove, with a picture and reactions](docs/chat.png)

clove speaks xmpp, so you pick a server you like and write to friends there or on other servers. if yours is on [i2p](https://i2pd.website), it never learns your ip address. a normal server does, unless you turn on tor.

what you write, send and say is encrypted on your computer before it goes anywhere. between two clove users that encryption is post-quantum, which means it is made to hold up against the computers people are still trying to build. the one exception is public groups. nothing in them is encrypted, and clove tells you so before you go in.

you also decide who gets your messages. your friend reads you six words, you type them, and from then on clove trusts that device. it never does that by itself, not even for a second computer of your own.

## what you can do with it

- write to one person or a private group, with replies, edits, reactions and search
- call somebody, over i2p, or directly if you are both fine with showing your ip address
- send files, and see pictures right in the chat. jpg, png and webp photos lose the place and time hidden in them first
- let messages disappear after a while. clove saves none of them anyway, unless you ask it to
- lock it when you get up. a second passphrase deletes the account from your computer, for the day you need that
- talk to friends who use another xmpp app with omemo
- use the mouse, or never touch it. there are 14 themes, your own keys, and room for two chats side by side

the part of clove that draws text and pictures from other people runs sealed off. it has no network and can't write files, so a bad picture has a hard time doing any harm.

![a voice call in clove](docs/call.png)

## install

clove runs on linux. get it and let the script do the work:

```sh
git clone https://github.com/zygerria/clove
cd clove
./install.sh
clove
```

it builds everything and puts it into `~/.local/bin`. if something is missing, it tells you the command to get it. the first time takes some minutes, so go make some tea.

for i2p servers and calls over i2p you also need an i2p router, like i2pd, running with its normal settings. a normal server needs nothing else, or tor if you want to hide your ip address from it.

<details>
<summary>building it by hand</summary>

you need a c compiler, make, pkg-config, git, rust 1.89 or newer, protoc, openssl 3.2 or newer, expat, opus and libpulse. first the encryption library, once:

```sh
mkdir -p ~/.cache/clove-build && cd ~/.cache/clove-build
git clone https://github.com/resonchat-org/pq-omemo-2
cd pq-omemo-2 && git checkout dde773cf8d663e69f7de0bf2cfda9c534fd113cb
cd go/rust && cargo rustc --release --crate-type staticlib --target-dir ~/.cache/clove-build/target
```

with rustup, put `RUSTUP_TOOLCHAIN=stable` in front of `cargo`. then in the clove folder:

```sh
cd core && make clove clove-screen
```

keep both programs in the same folder. ports and the programs clove starts are set in `core/config.h`.

</details>

some extras are nice to have: ueberzugpp for sharp pictures on x11, xclip or wl-clipboard to copy, ffmpeg for music, notify-send for popups.

## your first chat

1. start clove. it asks if you want a new account or already have one, and for a passphrase. remember that one, nobody can reset it. not every server lets you sign up, and connecting can take a minute.
2. click "copy my address" and send it to your friend. they do the same.
3. click "start a chat" and type their address.
4. click "verify" at the top of the chat. your friend reads you their six words, in person or on the phone, and you type them. then you swap.

you can start writing before that. it waits, and goes out once you verified them. if you get lost, `/help` shows every key and command, and `clove help` what you can type behind `clove`.

## before you rely on it

- clove is new, and nobody outside checked its security yet. don't bet your life on it.
- your server can't read your private chats, but it knows who you talk to and when. a normal server also sees your ip address, unless you turn on tor. clove asks about that when you add the account, and `/settings` has it too. tor has to be running, clove never goes around it. servers are then looked up at 9.9.9.9, through tor. some servers refuse tor.
- pick the same kind of server as your friend. i2p servers and normal ones usually can't reach each other. you can have an account on both, `/account` switches between them.
- most servers never see your password when you log in. a few, like disroot and monocles, only take the password itself. clove tells you and asks first. use one there that you use nowhere else.
- a direct call shows your ip address to the other side. clove warns you and asks first.
- with friends who use another app, the encryption is usually the older one, without the post-quantum part. we tested messages and replies with one real app so far, poezio.

[STATUS.md](STATUS.md) is the long version: everything clove can do, what was never tested, and where its protection ends.

## thanks

a big thank you to [mierenhoop](https://github.com/mierenhoop), who wrote [picomemo](https://github.com/mierenhoop/picomemo). it is omemo in a small amount of plain c, and it is why clove can talk to people on other xmpp apps. it comes with clove, unchanged. if you ever need omemo in a project of your own, look there first.

the post-quantum encryption stands on work by [resonchat](https://github.com/resonchat-org/pq-omemo-2), [monocles](https://codeberg.org/monocles/pq-omemo-2) and [signal](https://github.com/signalapp/libsignal), and the screen is drawn with [ratatui](https://github.com/ratatui/ratatui). everybody else is in [NOTICE.md](NOTICE.md).

## contact

found a bug, or got stuck? write to zygerria@cock.lu.

## license

the finished program is agpl-3.0-only, most of its files are gpl-3.0-or-later. [LICENSE](LICENSE) has the details.
