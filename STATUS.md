# what clove can do

everything it does, and what you should know before you rely on it. how to install and start it is in `README.md`, licenses are in `NOTICE.md`.

## what works

**chat**
- post-quantum encryption between clove users, the older omemo 2 and 0.3 for others
- somebody who uses clove and another app at once can read you in both: the other app gets its own copy in normal omemo. those messages are marked as not post-quantum, clove says so once
- any app: normal omemo is used by itself when somebody has no post-quantum keys, or lost them. for somebody you verified clove asks first (`/older`)
- friends whose app has no encryption: what you write waits, clove says so once, and `/plain` sends it as normal text after you agreed. it works in every chat with one person, also if they could encrypt. edits, deleting, reactions and files work there too, the way other apps know them. everything is marked as not encrypted. `/plain off` takes it back
- a warning comes once per chat, also after a restart. the same notice twice in a row shows only the last one
- somebody new gets your messages right away, encrypted, also while they are offline. clove says that you didn't verify them yet. the moment you verify one of their devices, only verified ones get anything. `new people` in `/settings` makes everything wait until then
- your own other devices, private groups and calls always need a verified device. verifying shows at once, without a restart
- fingerprints show as words, like "castle river north", easier to read aloud. tab shows the letters, for friends with another app or an older clove. typing takes both
- private groups, replies, editing, reactions (`+` or `/react heart`), sent and seen marks, search, emoji by name
- public groups too, but nothing in them is encrypted. `/join` says what you risk and doesn't go in, `/public` and a name does. it stays written in red at the top and where you type. no files, timers, edits, reactions or deleting there
- messages written while offline are kept and sent later
- the same with `new people` on wait: what you write goes out by itself once you verified them. right click it, or `/unsend`, to take it back. in groups it is still not sent
- delete a message for both sides: right click it, or `/unsend` for the last one
- messages can disappear after a time you choose, `timer for new chats` in `/settings` does it by itself for everybody you verify from then on. saving them is off until you turn it on
- voice messages: `ctrl+r` or `/record` starts, again sends it, `ctrl+x` or `/record off` throws it away. ten minutes at most. it is never on your disk unless it is encrypted, and it goes out like any other file, so other apps can play it. locking or a call stops the recording and keeps it, nothing is sent until you say so. not in public groups
- forward a message or a file to another chat: right click it, `/forward`, or `f` after esc. a file is not sent to the server again, they get the same address. clove doesn't say who wrote it. if the other chat is not encrypted it asks first, files never go into a public group
- in a group, your name stands out when somebody writes it or answers you, and the chat shows an `@`. `@` and tab completes their names. `/mute names` keeps a group quiet until somebody writes yours. in a public group only the name you chose there counts
- pin chats to the top of the list with `/pin`, and messages to the top of a chat: right click them, or `p` after esc. `/pins` lists them. only you see that. a pinned message is gone after a restart if you don't save messages, and a timer still takes it away
- blocking, muting, your own names for people, profile names and pictures
- a profile picture is looked up when you open the chat, for everybody you wrote to or accepted, verified or not. it is kept in the encrypted account file, so nobody is asked when clove starts
- full name, website and email in `/settings`, all empty until you fill them in. `/profile` shows what somebody made public. what you saved with another app stays, clove only changes the field you changed
- `/status away back at six`, or online, or busy. only people you let see it with `/share` do, `/share off` stops that
- files, up to what the server allows. in post-quantum chats the server only sees a rounded up size. titles for links, off until you turn them on
- click a file or `/view`: clove asks if you want to open it and says how. text and pictures open inside clove, music plays in the background (`/stop` ends it, needs ffmpeg and paplay), video, pdf and documents open in the program you have for them. programs and unknown files are only saved. `/files` lists it all
- links lose the codes that can tell who shared them, like `si` from youtube or `utm_source`. clove says when it did that
- invisible letters are taken out of names and of what you send or copy. they can make two names look the same, or mark a text to find out who passed it on
- a file dragged into the window, or its path pasted, asks if you want to send it
- a picture you opened also shows small in the chat. the other side sees its real name, the server doesn't
- photos lose what is hidden in them before they are sent, like where and when they were taken. for jpg, png and webp. they still turn the right way up
- somebody you don't know lands in `/requests` first, without a sound. how many are waiting stands at the top of the chat list. accept, or block. accepting doesn't trust their device

**servers**
- i2p servers, over a private i2p connection
- normal servers too, clove finds them through dns and uses tls from the start if they have it. it tells you before the first connection that such a server sees your ip address
- or over tor, for the connection, files, link titles and looking up the server. without a running tor clove stays offline instead of going around it. a server's onion address works too: `clove login name@server address.onion`
- if a server asks for a captcha, clove draws it when you sign up, sharp if ueberzugpp is installed
- some servers only take the password itself (sasl plain). clove says so and asks when you add the account, and needs a valid certificate. an account that was added without that never sends it, even if the server asks for it later
- a friend who adds you from another app shows up in `/requests`
- `/contacts` is the contact list your server keeps, with who didn't accept you yet
- the login is tied to the encrypted connection where the server can do that, so nobody in between can take it over
- `/create hikers` makes a group without knowing the name of the group server, `/join` works the same
- when a server refuses a message or a friend request, clove shows the reason it gave. accounts on i2p and on normal servers usually can't reach each other, clove says so instead of trying forever

**calls**
- over i2p, over a relay, or direct. a direct call sounds better but shows both ip addresses, so each side is asked first
- i2p calls only work between two cloves. the other two are the kind other apps know (jingle, with dtls-srtp), so they can call you and you can call them: only sound, no video. it was written from the standards and tested against another implementation, aiortc, but not with a real phone app yet
- the relay is the one of your own server (turn, over udp), not every server has one. it sees your ip address, when a call is made and how much is sent, but it can't listen. the other side sees only the relay. if your server has none, clove says so, and nothing is sent directly without your yes
- somebody can only be called once you verified a device of theirs. the keys of a call are proven with the encryption of your chat: between two cloves with the post-quantum one, with another app with omemo 0.3. an app that doesn't do that, like converse in a browser, can't be called
- your server sees that a call is made, and the addresses in it when it is direct. an i2p call is only an encrypted message to it
- on an i2p account or with tor on there is no relay, and clove doesn't tell other apps that it can be called, so there it is over i2p or, after the warning, direct. a direct call never goes through i2p or tor
- clove from before this can't make direct calls with this one, both need the new version
- a call shows who it is and if it is over i2p, a relay or direct, with buttons to accept or decline. `ctrl+y` accepts, `ctrl+x` declines or hangs up, `ctrl+t` turns your microphone off
- a button next to their voice mutes it, or `/voice`. only you don't hear them then, they aren't told, and you still see when they talk
- shows the time, how loud each side is and how much sound was lost
- microphone and speakers can be chosen in `/settings`
- show your screen in a call between two cloves, over i2p or direct, not over a relay: the button at the top of the call, or `/screen`. clove asks on a page of its own what they should see: all of it, a part you draw with the mouse, or one window. then what they should hear: nothing, one program, or everything but the call. nothing is sent before they agree, and only a part you draw is recorded before that, to draw it. `/screen` again, locking or hanging up stops it
- `/watch` opens the screen they show you in a window, it needs mpv and ffmpeg. it is a normal window: `f` or a double click is fullscreen, it can have any size and go to any workspace. what they send is opened by a program without network that can't write files, mpv only gets finished pictures
- while a screen is shown, both sides have a panel for it, with how sharp and how fast it is right now. both can choose the picture: `smooth` is 720p and up to 30 a second, `sharp` up to 1080p and 10 a second, for reading, `light` 360p and 15 a second. the one who watches sets how loud it is or mutes it, the one who shows can turn the sound off, then it isn't recorded either. `/stream` does the same from the keyboard
- direct it stays close to 30 a second down to 1 mbit upload: if the connection is slow, clove makes the picture less sharp first and only then leaves some out, and it connects again by itself. over i2p it tries the same, but how much gets through changes all the time: in our tests 9 to 24 a second, mostly 1 to 4 seconds late, with pauses of some seconds, once 13. it opens after 10 to 30 seconds, clove gets the tunnels ready when the call starts

**the screen**
- menus on `ctrl+o` and on a right click, most things can be clicked
- pictures are sharp in kitty, ghostty, foot, wezterm, konsole, mlterm and contour, and on x11 with ueberzugpp. coloured blocks everywhere else, and always inside tmux
- everybody has a coloured box with their first letter, or only their name if letter boxes are off. a profile picture takes its place at the top of a chat and when they call, and, where pictures are sharp, in the list of chats and next to messages too. `show pictures` in `/settings` turns them off
- your own look in `/settings`: main colour, letter boxes, frames, spacing, width of messages, where the chat list is and how wide, and the keys at the bottom
- a mistyped command says which one you probably meant
- buttons light up under the mouse. alt+1 to alt+9 are the chats, alt+0 is clove
- two chats side by side, `alt+s` or `/split`. it needs a wide window
- your own keys, like `/bind f5 /mute`. `/bind` lists them
- drag over text to copy it
- 14 themes in `/theme`, one uses the colours of your terminal
- `hide when away` in `/settings` hides everything while you are in another window, for when you share your screen or somebody looks over your shoulder. your terminal has to tell clove about it, most do, tmux only with `focus-events on`
- `ctrl+l` locks it until your passphrase is typed, `/settings` can do that by itself after some time. messages and calls still come in
- `/second` sets a second passphrase. typed instead of the normal one, when clove starts or is locked, it deletes the account on this computer at once and clove looks like it was never used
- passphrases show as asterisks while you type, `/settings` turns that off. off leaves an empty file, `account.quiet`, next to the account file, because clove can't read the settings before it has the passphrase

**account**
- signing up, logging in and bringing an account back are pages with fields when clove starts. a mistake is explained there and only the wrong part is asked again, esc goes back
- `/address` copies your address, alone or as a link with the keys of your verified devices, for clove, monocles, conversations and monal. `/open` takes such a link from them, and from gajim and dino, and verifies the friend with it, after asking if you got it from them directly
- several accounts: `/account work` or `./clove as work`. each has its own file and passphrase
- `/delete` deletes the account on the server and everything saved here, after asking for the passphrase
- `./clove passphrase` changes the passphrase
- a popup for new messages and calls while you look elsewhere, if notify-send and a notification program are installed. it only says "new message" or "incoming call", never who or what
- `/find words` searches all your chats, `/close` takes one off the list until one of you writes
- with saved messages, what you haven't read is still marked as new after a restart. without them, clove asks before you quit and lose it
- `/backup` saves an encrypted copy in your home folder, `./clove restore file` brings it back. it opens with the passphrase you had when you made it
- `./clove move` packs everything for another computer and deletes it here

## not tested yet

chat, groups, files and calls were used over real i2p. chat, files and a group were also used between two real normal servers, and over real tor with two accounts on one server, where calls over i2p worked too. messages and replies went both ways with another app, poezio, with omemo 0.3. a public group was used on one real normal server, with a plain xmpp program in it too. these were not:

- phone apps, like monocles, on the other side. with converse in a browser, messages were tried in both directions, encrypted and not, and it showed a status after `/share`, a profile and a picture
- groups across two i2p servers
- calls between two different normal servers, only on the same one
- calls with a real phone app, like conversations or monal, and with dino. calls over the relay of a real server. a call ends when a phone changes from wifi to mobile
- reactions and file names with another app
- a picture somebody else set in converse or another app, outside of the tests
- copying on wayland
- showing a real screen to somebody else. mpv was tried with made-up pictures, everything around it with made-up screens and connections
- sharp pictures in a real kitty, ghostty, foot, wezterm, konsole or contour, only decoded with another program
- deleting a message in monocles from here, or the other way round
- a voice message from a real microphone, and playing one in another app. ffmpeg opens them, and everything else was tried with made-up sound

## good to know

- clove is new, and nobody outside checked its security yet.
- until you verify somebody, their server could give clove a device of its own and read what you write to them, files too. somebody who only listens can't. so verify before you write something that matters, or let new people wait in `/settings`.
- some normal servers refuse messages from people you didn't accept yet. then your first message waits, clove says so, and it goes out again once they accept you.
- a link with keys is only as safe as the way it came. whoever carries it could swap the keys, so give it in person or over another app you trust. gajim and dino open it, but don't read the keys, friends there compare them by hand.
- a link from clove holds the post-quantum and the older key. if a friend has a post-quantum device and their link only the older key, nothing goes out until you verify the post-quantum one.
- if somebody had post-quantum keys and they are gone, clove goes on with normal omemo and says so. a server can force that by hiding the keys. for somebody you didn't verify their server could always read along with a device of its own, only `/verify` rules that out. for somebody verified, or if a key of theirs changed, clove asks first. if no keys are left at all, clove can't know if they use another app now or if a server hides them to read along. it says so and waits, and only `/plain` lets the message go. ask them some other way first. for somebody new nobody can tell the difference between an app without encryption and a server that hides their keys either.
- a forwarded file is still the same file on the server it was sent to first. that server can see that somebody else fetches it too, and if it deletes the file, it is gone for everybody. what was hidden in a photo somebody else sent you is still in it when you forward it.
- a file in a chat without encryption can be opened by everybody who has its address, also by both servers.
- without encryption both servers can read, keep and change what you both write, or write something in their name. the same goes for files, edits, deleting and reactions there. in private groups nothing goes out or is shown without encryption.
- people clove already knew before it could do that, and those you stopped trusting, still get nothing until you verify them.
- edits, deleting, reactions and timers from somebody are ignored until you verified them. their side does the same with yours. a stranger learns nothing, not even that a message arrived, before you accept them.
- a friend's app can announce two encryptions but only read one. clove uses the one their verified device last wrote with, so if they can't read your first message, let them write once.
- some apps, like poezio, never say that a message arrived. then it stays at sent.
- your server does know who you talk to and when. your profile and your status are not encrypted either.
- replies carry the quoted text, and between two people also a mark other apps understand. with omemo 0.3 that mark can't be encrypted, so the server sees which message you answer, not what it says. in groups there is only the quoted text.
- with an account on a normal server, clove puts everybody you write to on your contact list there, because some servers throw away messages from people who aren't on it. clove tells nobody if you are online unless you used `/share`, so other apps may show you as offline or as waiting for an answer. on i2p servers nothing is put on a list.
- some public i2p servers can't reach each other. if a message to another server never arrives, try an account on the same server.
- some servers only work through the router's shared proxy. clove says so when that happens, it means the connection can be linked to your other i2p traffic.
- some normal servers suspend new accounts, or want more than a name, a password and a captcha. sign up on their website then.
- deleting your account doesn't delete what others already got from you.
- disappearing messages are deleted by the other person's program too, but nobody can stop a photo of the screen.
- deleting for both sides only asks the other program. an app that can't do it, or doesn't want to, keeps the message. in groups only clove finds the right one. with the oldest encryption, omemo 0.3, the server can change which message is meant, the same goes for edits. a file you sent stays on the server, but without the message nobody new gets its key.
- opening a file saves it to ~/Downloads first. a program that opens a document may load things from the internet with your real ip, so clove starts on "not now" there.
- when several people write to somebody for the first time while they are offline, some can pick the same one-time key. between clove users that is fine: a used key is kept for ten minutes, longer until missed messages are fetched, and then deleted. only a first message that was stuck on its way for longer than that can't be read. whoever gets hold of the computer and the passphrase in that time could also read those first messages. with the older encryption the second first message is lost, and in a group with many people that isn't rare: "a message could not be read" shows up, clove repairs it by itself, and the next message arrives. send the first one again.
- the size of a file is only hidden when everybody in the chat has post-quantum encryption, and not when the rounding would make it too big for the server. in other chats the server also sees the ending of its name, like jpg. another app with this encryption saves the file with some extra bytes at the end. pictures and films still open.
- a message with more than 65536 letters is cut off on the screen.
- with `new people` on wait, a file for somebody you didn't verify yet goes to your server at once, encrypted, only the message with its key waits. servers delete old files, so if verifying takes weeks, send it again.
- a backup comes back as a new device: your friends have to verify it again, and what was sent to you in between can't be read. that is on purpose, two copies of the same device would break the encryption. messages with a timer and unsent ones are not in it.
- a moved account goes on exactly as before, but the file works once. don't copy it.
- clove can't take hidden data out of heic photos, films or pdfs. it says so for heic and films, after that it sends them as they are.
- with omemo 0.3 the mark that a message arrived is sent without encryption, the server knows that anyway. the mark that you read it isn't sent at all there.
- somebody who can change your files can put an older copy of your account file back, clove doesn't notice that.
- the time on a message is what the other person's program says, a changed one can lie about it.
- in a public group everybody, now or later, can read and keep what you write, and so can your server and the one of the group. nobody is verified, a name proves nothing: names of others start with `~` there, so they don't look like your friends. some groups show your address to everybody, others only to their server and the people who run them, clove says which before you join. if that changes later, clove leaves and asks again. use a name that doesn't lead to you, and a separate account if it must not be linked to you.
- clove doesn't fetch what was said in a public group while you were away.
- a private group never turns into a public one by itself. if its server opens it, clove leaves and sends nothing. to join it as a public one, `/leave` it first.
- in the saved history of a group, clove believes the group's server about who wrote a message.
- saving a file doesn't work if ~/Downloads is on a fat or exfat drive.
- a reaction is encrypted, but the server sees that something was sent. with omemo 0.3 it arrives as a normal text.
- clove uses one account at a time, `/account` closes one and opens the other. their names are file names, anybody who can see your files can read them. using two at the same time, or one right after the other, can tell servers that they belong together.
- `/stop`, and closing clove, stops the music of every clove that is open.
- in two chats side by side, messages in the other one count as new until you go there.
- the screen runs sealed off, without network or writing files. if somebody still broke into it, over a picture for example, they could do what you can type: verify a device or send a file.
- the second passphrase only deletes this one account, here. it can't reach copies somebody already made, backups, files in ~/Downloads, your other accounts, or the account on the server. an ssd can keep old pieces of a file for a while, they are encrypted. in some countries deleting things when the police ask for them is a crime.
- short links, like the ones from tiktok, can say who shared them in the address itself. clove can't see that. letters that only look alike, like a cyrillic a, stay too.
- the timer for new chats only works for their messages once they verified you too.
- nothing in a terminal can stop or notice a screenshot, not here and not on the other side. `hide when away` only helps while you are in another window.
- showing your screen only works on x11, not on wayland. who watches with speakers sends the sound back with their microphone, clove can't take it out again. headphones help.
- they can take pictures of what you show, and nothing clove shows is hidden from it. with one window they also see what lies on top of it.
- somebody who watches the connection can't see your screen, but can see how much is sent, so they can tell when something moves on it.
- if a server says it can tie the login to the connection, but not how, clove logs in without that. it would lock out old servers otherwise.
- locking keeps people away from the keyboard. it doesn't help against programs that already run as you. a call goes on while it is locked, with your microphone on.

## could come next

- typing notices, they show when you are active
- several accounts online in one window
- showing your screen on wayland
