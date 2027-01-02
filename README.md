<p align="center"><img src="docs/logo.svg" width="96" alt=""></p>
<h1 align="center">clove</h1>
<p align="center">private xmpp chat and voice calls in your terminal, over i2p, tor or clearnet.</p>
<p align="center"><a href="#install">install</a> · <a href="#your-first-chat">your first chat</a> · <a href="#before-you-rely-on-it">before you rely on it</a></p>

![clove: a chat with profile pictures and a photo, a voice message, a call, and a look through the themes](docs/demo.gif)

<p align="center"><sub>the real program with made-up friends. pictures are this sharp in terminals like kitty and foot, or on x11 with ueberzugpp. elsewhere they are blocks of colour, and people get a box with their first letter.</sub></p>

## why clove

xmpp is a great idea that can feel like homework. in many apps a call can show your ip address to the other side, and some turn calls off once you use tor. many trust a friend's new device by themselves, because the careful way means comparing long rows of letters and numbers. and the terminal clients we know can't call at all.

clove does it differently. calls go over [i2p](https://i2pd.website), so neither of you sees the other's ip address, unless you both agree to a direct one. friends with another app can be called too, the normal way. no device is trusted until you say so, not even your own second computer. and checking a friend is easy: they read you six words, you type them, done.

- **your friends can keep their app.** you pick a server you like and write to anybody whose app has omemo.
- **it is encrypted before it leaves your computer.** between two clove users that is post-quantum, made to hold up against computers people are still trying to build.
- **it forgets.** no message is saved unless you ask for it, and a second passphrase deletes the account from your computer, for the day you need that.

![an incoming call in clove, over i2p](docs/call.png)

## what else is in it

- private groups, replies, edits, reactions, search and messages that disappear after a while
- your friends' faces in the list of chats and next to what they write, like in any texting app. clove keeps them in your encrypted account file and asks for new ones when you open a chat, not every time it starts
- show your screen in a call, with the sound of one program or all of them, never the call itself. clove asks what they should see and hear first, and it stops when you hang up or lock
- a button in a call that mutes the other person, only for you. they aren't told
- voice messages: `ctrl+r`, talk, `ctrl+r` again. they never touch your disk unless they are encrypted, and other apps can play them
- pin the chats and messages you keep looking for, pass things on to another chat, and mute a group until somebody writes your name
- files, and pictures right in the chat. jpg, png and webp photos lose the place and time hidden in them first
- public groups too. they are the one thing that isn't encrypted, and clove tells you so before you go in
- a lock for when you get up, and two chats side by side when there is room
- a status and a small profile, if you want one. nobody sees when you are online unless you let them
- the mouse for nearly everything, or your own keys if you never want to touch it
- a sealed off screen: the part that draws text and pictures from other people has no network and can't write files, so a bad picture has a hard time doing any harm

![recording a voice message in clove, above a chat with a photo and a pinned message](docs/demo.png)

and 14 themes. one of them uses the colours your terminal already has.

![six of the themes in clove](docs/themes.png)

## showing your screen

![choosing a window and what they hear, then changing the picture while it runs](docs/share.gif)

in a call, press the button or type `/screen`. clove asks what they should see: everything, a part you draw with the mouse, or one window. then what they should hear: nothing, one program, or all of them but not the call. they get asked too, and nothing is sent before they say yes.

![looking at somebody's screen, making it quieter and sharper](docs/watch.gif)

their screen is a normal window, so make it as big as you like, press `f` for fullscreen or move it to another workspace. both of you can change the picture while it runs: smooth for films, sharp for reading, light for a slow connection. on a direct call that is up to 30 pictures a second, with 1 mbit upload it still was in our tests. over i2p it depends on the tunnels you get, in our tests 9 to 24, some seconds late and sometimes with a pause, so be patient with it. it works on x11 for now, not on wayland.

## install

clove runs on linux. the quick way, for x86_64, gets the finished programs from the [releases](https://github.com/zygerria/clove/releases):

```sh
curl -fLO https://raw.githubusercontent.com/zygerria/clove/main/get.sh
sh get.sh
```

they need openssl 3.2 or newer, so debian 13 works and debian 12 doesn't. if something is missing, the script tells you what to install. run it again to update.

or build it yourself and let the script do the work:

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

some extras are nice to have: ueberzugpp for sharp pictures on x11, xclip or wl-clipboard to copy, ffmpeg for music, notify-send for popups. to show your screen you need ffmpeg and xprop, on x11, and to look at somebody else's ffmpeg and mpv.

## your first chat

1. start clove. it asks if you want a new account or already have one, and for a passphrase. remember that one, nobody can reset it. not every server lets you sign up, and connecting can take a minute.
2. click "copy my address". with your keys in it, a friend with clove, monocles, conversations or monal has you verified from the start. everybody else gets only the address. they do the same for you.
3. click "start a chat" and paste what they gave you. if it has keys, clove asks if you got it from them directly. only say yes if it came in person or over another app you trust.
4. no keys in it? click "verify" at the top of the chat. your friend reads you their six words, in person or on the phone, and you type them. then you swap.

you can write before that, also while your friend is offline. it goes out encrypted, but until you compared the words, their server could slip in a device of its own and read along. if that is too risky for you, set `new people` in `/settings` to wait until verified. if you get lost, `/help` shows every key and command, and `clove help` what you can type behind `clove`.

## before you rely on it

- clove is new, and nobody outside checked its security yet. don't bet your life on it.
- your server can't read your private chats, but it knows who you talk to and when. a normal server also sees your ip address, unless you turn on tor. clove asks about that when you add the account, and `/settings` has it too. tor has to be running, clove never goes around it. servers are then looked up at 9.9.9.9, through tor. some servers refuse tor.
- pick the same kind of server as your friend. i2p servers and normal ones usually can't reach each other. you can have an account on both, `/account` switches between them.
- most servers never see your password when you log in. a few, like disroot and monocles, only take the password itself. clove tells you and asks first. use one there that you use nowhere else.
- a direct call shows your ip address to the other side. clove warns you and asks first. if your server has a relay for calls, `/call relay` hides it from them, but your server sees it.
- calls over i2p only work between two cloves. calling another app goes directly or over the relay, and needs a verified device of theirs. from an i2p account or with tor on there is no relay. it is the kind of call conversations, monal and dino use, but we only tested it with a test program so far, not with a real phone.
- your friends can use any app. clove picks the best encryption it has. some apps have none, or have it turned off: then your message waits, and `/plain` lets you write anyway, after telling you who can read it. it works in every chat, `/plain off` takes it back, and the chat stays marked as not encrypted. if they had encryption before and it is gone, ask them first, because a server could be hiding it.
- with friends who use another app, the encryption is usually the older one, without the post-quantum part. we tested messages and replies with one real app so far, poezio.

[STATUS.md](STATUS.md) is the long version: everything clove can do, what was never tested, and where its protection ends.

## thanks

a big thank you to [mierenhoop](https://github.com/mierenhoop), who wrote [picomemo](https://github.com/mierenhoop/picomemo). it is omemo in a small amount of plain c, and it is why clove can talk to people on other xmpp apps. it comes with clove, unchanged. if you ever need omemo in a project of your own, look there first.

the post-quantum encryption stands on work by [resonchat](https://github.com/resonchat-org/pq-omemo-2), [monocles](https://codeberg.org/monocles/pq-omemo-2) and [signal](https://github.com/signalapp/libsignal), and the screen is drawn with [ratatui](https://github.com/ratatui/ratatui). everybody else is in [NOTICE.md](NOTICE.md).

## contact

found a bug, or got stuck? write to zygerria@cock.lu.

## license

the finished program is agpl-3.0-only, most of its files are gpl-3.0-or-later. [LICENSE](LICENSE) has the details.
