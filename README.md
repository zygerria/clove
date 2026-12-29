<p align="center"><img src="docs/logo.svg" width="96" alt=""></p>
<h1 align="center">clove</h1>
<p align="center">encrypted chat and voice calls over i2p or the normal internet, in your terminal</p>

![a chat in clove, with a picture and reactions](docs/chat.png)

clove speaks xmpp. with an account on an [i2p](https://i2pd.website) server, that server never learns your ip address. an account on any normal xmpp server works just as well, over tor if you like. what you write, send and say is encrypted on your computer, with post-quantum encryption between clove users. only public groups are not, and clove warns you before you join one. no device is ever trusted by itself: you compare a few words with your friend, and only then it gets your messages.

- **private groups**, replies, editing, reactions, search
- **public groups**, only after a warning: nothing in them is encrypted
- **voice calls** over i2p, or direct if both sides agree to show their ip address
- **files and pictures**, shown in the terminal. photos lose the place and time hidden in them first
- **disappearing messages**, and nothing is saved unless you turn that on
- **mouse and keyboard**, 14 themes, your own keys, two chats side by side
- **a lock**, and a second passphrase that deletes everything
- **speaks normal omemo too**, for friends with another xmpp app
- **a sealed off screen**: the part that draws text and pictures from others has no network and can't write files

![a voice call in clove](docs/call.png)

## install

linux only. for an i2p server and for calls over i2p you need an i2p router, like i2pd, running with its normal settings. for a normal server you need nothing else, or tor if you want to hide your ip address from it. download this repository, then in its folder:

```sh
./install.sh
clove
```

the script builds everything and puts it into `~/.local/bin`. if something is missing it tells you the command to get it. the first time takes some minutes.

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

optional: ueberzugpp for sharp pictures on x11, xclip or wl-clipboard to copy, ffmpeg for music, notify-send for popups.

## first steps

1. clove asks if you want a new account or already have one, and for a passphrase. nobody can reset the passphrase. not every server lets you sign up, and connecting can take a minute.
2. click "copy my address" and send it to your friend. they do the same.
3. click "start a chat" and type their address.
4. click "verify" at the top of the chat. your friend reads you six words, in person or on the phone, and you type them. they do the same with yours.

what you write before that waits, and goes out once you verified them. `/help` shows every key and command, `clove help` what you can type behind `clove`.

## good to know

- clove is new, and nobody outside checked its security yet. don't bet your life on it.
- your server can't read anything, but it knows who you talk to and when. a normal server, one that isn't on i2p, also sees your ip address, unless you turn on tor. clove asks when you add the account, and `/settings` has it too. tor has to be running, clove never goes around it. servers are then looked up at 9.9.9.9, through tor. some servers refuse tor.
- accounts on i2p servers and accounts on normal servers usually can't write to each other, because their servers can't reach each other. pick the same kind as your friend. you can have both, `/account` switches between them.
- most servers never see your password when you log in. a few, like disroot and monocles, only take the password itself. clove tells you and asks first. use one there that you use nowhere else.
- a direct call shows your ip address to the other side. clove warns you and asks first.
- with friends who use another app, the encryption is usually the older one, without the post-quantum part. messages and replies were tested with one real app, poezio.

[STATUS.md](STATUS.md) has the whole list: everything clove can do, what was never tested, and where its protection ends.

## contact

zygerria@cock.lu

## license

the finished program is agpl-3.0-only, most of its files are gpl-3.0-or-later. see [LICENSE](LICENSE). the encryption is built on work by signal, monocles, resonchat and mierenhoop, and [NOTICE.md](NOTICE.md) lists everything clove uses.
