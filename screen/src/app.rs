use crate::config::{ACCENTS, ASKED, CALM, CUT, FORWARD, FOUND, HUGE, KEEP, LONG, QUALITY, SLOTS, SMALL, THEMES, WAVE};
use crate::emoji::EMOJI;
use crate::picture::Way;
use crate::{draw, picture, words};
use ratatui_crossterm::crossterm::event::{Event, KeyCode, KeyEventKind, KeyModifiers, MouseButton, MouseEventKind};
use image::RgbImage;
use ratatui_core::layout::{Position, Rect};
use std::borrow::Cow;
use std::collections::{BTreeMap, HashMap, HashSet, VecDeque};
use std::fs::File;
use std::io::{Read, Write};
use std::ops::Range;
use std::os::unix::fs::FileExt;
use std::os::unix::net::UnixStream;
use std::time::{Duration, Instant};

pub const HOME: &str = "clove";
const WAITS: &str = "waits until you verify them";

pub const COMMANDS: &[(&str, usize, &str)] = &[
    ("/open", 0, "name@server: start or show a chat. the link of a friend works too"),
    ("/contacts", 0, "the contact list on your server, also who was added with another app"),
    ("/verify", 2, "see their devices, compare one and trust it"),
    ("/unverify", 2, "fingerprint: stop trusting a device"),
    ("/older", 2, "use the older omemo for somebody who lost their post-quantum keys, or off"),
    ("/plain", 2, "write without encryption in this chat, or off. it says first who can read that"),
    ("/keys", 1, "see their devices, or your own"),
    ("/name", 0, "what to call this person, only you see it"),
    ("/address", 0, "copy your own address, with or without your keys"),
    ("/settings", 0, "your name, picture, colours and privacy"),
    ("/nick", 0, "the name others see for you"),
    ("/status", 0, "online, away or busy, and a few words if you like. only people you /share it with see it"),
    ("/share", 2, "let this person see when you are online and your status, or off"),
    ("/profile", 1, "the name, website and email they made public, or your own"),
    ("/forget", 0, "fingerprint: remove an old device of yours"),
    ("/send", 2, "file: send a file"),
    ("/view", 0, "open a file, the chosen or the last one, it asks first"),
    ("/get", 0, "save a file to ~/Downloads, the chosen or the last one"),
    ("/files", 0, "what happens with each kind of file"),
    ("/stop", 0, "stop the music"),
    ("/record", 0, "a voice message for this chat. again sends it, off throws it away"),
    ("/forward", 0, "send the chosen message or file, or the last one, to another chat"),
    ("/react", 0, "answer a message with an emoji, like /react heart"),
    ("/menu", 0, "what you can do here, same as ctrl+o"),
    ("/call", 2, "opens the call menu, or say i2p, relay or direct"),
    ("/answer", 0, "answer a call, /answer direct skips the relay"),
    ("/yes", 0, "agree to a direct call"),
    ("/hangup", 0, "end a call or decline it"),
    ("/mic", 0, "turn your microphone off or on in a call"),
    ("/voice", 0, "their voice in a call off or on, only for you. they aren't told"),
    ("/screen", 0, "show your screen in a call, it asks first what they should see. again stops it"),
    ("/watch", 0, "look at the screen they show you, needs mpv. again closes it"),
    ("/stream", 0, "a shown screen: smooth, sharp or light, mute, louder, quieter, or 0 to 100"),
    ("/create", 0, "make a private group, like /create hikers"),
    ("/join", 0, "join a group, by its name or group@server. a public one says what you risk first"),
    ("/public", 2, "name: join this public group with that name, nothing in it is encrypted"),
    ("/members", 1, "who is in this group"),
    ("/invite", 2, "name@server: invite to this group"),
    ("/remove", 2, "name@server: remove from this group"),
    ("/leave", 1, "leave this group, its saved messages are deleted"),
    ("/edit", 0, "change your last message"),
    ("/unsend", 0, "delete your last message, for them too"),
    ("/timer", 2, "1 day, or off: messages disappear that long after reading"),
    ("/close", 0, "take this chat off your list, until one of you writes"),
    ("/find", 0, "words: search all your chats"),
    ("/clear", 0, "empty this chat here, saved messages are deleted, what waits is not sent"),
    ("/block", 1, "no more messages or calls from this person"),
    ("/unblock", 1, "undo that"),
    ("/mute", 0, "no notifications from this chat, again to undo. /mute names: in a group, only when somebody writes your name"),
    ("/pin", 0, "keep this chat at the top of your list, again to undo"),
    ("/pins", 0, "the messages you pinned in this chat"),
    ("/picture", 0, "file, or off: your profile picture"),
    ("/split", 0, "two chats side by side, again to go back"),
    ("/bind", 0, "your own keys, like /bind f5 /mute"),
    ("/account", 0, "use another account, or make one"),
    ("/theme", 0, "choose the colours, you see them right away"),
    ("/seen", 0, "on, or off: tell people when you read"),
    ("/stun", 0, "address:port, or default: server for direct calls"),
    ("/delete", 0, "delete your account, asks for your passphrase first"),
    ("/help", 0, "every key and command, or /help timer for what is about that"),
    ("/requests", 0, "strangers who want to write to you"),
    ("/accept", 0, "let a stranger write to you, like /accept name@server"),
    ("/backup", 0, "an encrypted copy of your account, in your home folder"),
    ("/lock", 0, "hide everything until your passphrase is typed"),
    ("/second", 0, "a second passphrase that deletes this account here at once"),
    ("/quit", 0, "quit"),
];

pub const SETTINGS: &[(&str, &str, &[&str], &str)] = &[
    ("nick", "your name", &[], "what others see instead of your address. it is not encrypted, anyone who knows your address can see it"),
    ("picture", "your picture", &[], "a png, jpeg or webp file, tab completes, or off. it is not encrypted, anyone who knows your address can see it"),
    ("fullname", "full name", &[], "leave it empty unless you want it known. it is not encrypted, anyone who knows your address can see it"),
    ("website", "website", &[], "it is not encrypted, anyone who knows your address can see it"),
    ("email", "email", &[], "leave it empty unless you want it known. it is not encrypted, anyone who knows your address can see it"),
    ("status", "status", &["online", "away", "busy"], "only people you /share it with see it, and the servers"),
    ("about", "status text", &[], "a few words, like back at six. only people you /share it with see it, and the servers"),
    ("theme", "theme", &[], "the colours, for you only"),
    ("accent", "main colour", &[], "of names, buttons and what is chosen, instead of the one of the theme"),
    ("letters", "letter boxes", &["on", "off"], "the first letter of everybody without a picture. off shows only names"),
    ("pictures", "show pictures", &["on", "off"], "profile pictures in the list of chats, next to messages and at the top of a chat"),
    ("frames", "frames", &["off", "on"], "thin lines around everything, instead of darker areas"),
    ("spacing", "spacing", &["roomy", "compact"], "compact leaves no empty lines, so more fits"),
    ("text", "width of messages", &["normal", "narrow", "wide"], "wide uses all there is"),
    ("list", "chat list", &["left", "right", "off"], "without it, ctrl+k finds a chat by its name"),
    ("width", "width of the list", &["normal", "narrow", "wide"], "how much room the chat list gets"),
    ("hints", "keys at the bottom", &["on", "off"], "the reminder in the last line. /help has all of them"),
    ("notify", "notifications", &["on", "off"], "the terminal bell and a small popup for new messages while you are elsewhere. the popup never says who or what. /mute silences one chat, calls always ring"),
    ("seen", "tell when you read", &["off", "on"], "people see that you read their message"),
    ("history", "keep messages", &["off", "1 day", "1 week", "1 month", "3 months", "1 year", "last 500"], "how long, encrypted in your account file, at most the last 500 of each chat. older ones are deleted, here and in the file, but not for the people you write with. off deletes all saved ones"),
    ("previews", "titles for links", &["off", "i2p", "on"], "adds the title when you send a link. your computer asks that site for it, the people you write to don't. i2p: only for i2p sites. on: for every site, those outside i2p see your ip address, unless tor is on"),
    ("microphone", "microphone", &[], "what you talk into, from the next call or voice message on"),
    ("speakers", "speakers", &[], "where you hear the other side, from the next call on"),
    ("stun", "stun server", &[], "finds your ip address for direct calls. address:port, or default"),
    ("lock", "lock by itself", &["off", "5 minutes", "15 minutes", "1 hour"], "after that long without typing, not during a call. ctrl+l or /lock does it right away. your passphrase opens it again"),
    ("tor", "tor", &["off", "on"], "hides your ip address from servers that are not on i2p: the connection, files and link titles all go through it. tor has to be running, without it nothing is sent. direct calls and links you open still show your ip address"),
    ("hide", "hide when away", &["off", "on"], "hides everything while you are in another window, also who is calling. it can't stop a screenshot while you are in clove, no program can"),
    ("people", "new people", &["write right away", "wait until verified"], "right away: somebody you didn't verify yet gets your messages too, also while they are offline. they are encrypted, but until you verify them their server could be reading along. waiting sends them nothing before that. your own devices, private groups and calls always have to be verified"),
    ("fade", "timer for new chats", &["off", "1 hour", "1 day", "1 week", "1 month"], "messages with people you verify from now on disappear that long after they are read. /timer changes it for one chat. groups and chats you already have stay as they are"),
    ("asterisks", "show asterisks", &["on", "off"], "one for each letter of a passphrase, when clove starts and when it is locked. off shows nothing, so nobody sees how long it is"),
    ("passphrase", "passphrase", &[], "to change it, close clove and type: clove passphrase. this screen never gets to see it"),
    ("second", "second passphrase", &[], "typed instead of the normal one, it deletes this account here at once, and clove looks new. /second sets it, or takes it away"),
];

pub const PARTS: &[(&str, &str)] = &[("nick", "you"), ("theme", "look"), ("notify", "messages"), ("microphone", "calls"), ("lock", "privacy")];

const WORDS: &[(&str, &str)] = &[
    ("/add", "/open"),
    ("/chat", "/open"),
    ("/msg", "/open"),
    ("/friends", "/contacts"),
    ("/roster", "/contacts"),
    ("/devices", "/verify"),
    ("/trust", "/verify"),
    ("/unencrypted", "/plain"),
    ("/file", "/send"),
    ("/exit", "/quit"),
    ("/logout", "/account"),
];

const KEYS: &[(&str, &str)] = &[
    ("ctrl+o", "menu of this chat"),
    ("right click", "menu of a message"),
    ("ctrl+k", "find a chat by its name"),
    ("alt+a", "next chat with something new"),
    ("alt+1 to alt+9", "go to that chat, alt+0 to clove"),
    ("ctrl+n, ctrl+p", "next chat, the one before"),
    ("alt+s", "two chats side by side, again goes to the other one"),
    ("ctrl+y", "accept a call"),
    ("ctrl+x", "hang up, or decline"),
    ("ctrl+t", "your microphone off or on"),
    ("ctrl+r", "record a voice message, again sends it, ctrl+x throws it away"),
    ("ctrl+l", "lock the screen"),
    ("ctrl+q", "quit"),
    ("tab", "completes commands, names and files"),
    (":heart", "emoji by name, tab or enter picks"),
    ("up, down", "what you typed before"),
    ("alt+enter", "a new line"),
    ("page up, page down", "scroll, the wheel works too"),
    ("drag", "selects text and copies it"),
    ("*bold* _italic_", "also ~struck~, `code` and > quotes"),
    ("/me waves", "says what you do"),
    ("esc", "vim keys, i goes back to typing"),
    ("j, k", "choose a message, enter opens its menu"),
    ("r, e, y, o", "reply, edit, copy, open its link or file"),
    ("f, p", "forward it, pin it"),
    ("+", "react with an emoji"),
    ("x", "delete your message, for them too"),
    ("g, G", "oldest, newest"),
    ("ctrl+u, ctrl+d", "scroll half a page"),
    ("J, K, u", "next chat, the one before, next new one"),
    ("/, n, N", "search, older, newer"),
];

#[derive(PartialEq, Clone, Copy)]
pub enum Mode {
    Insert,
    Normal,
    Find,
    Jump,
}

#[derive(Default)]
pub struct Entry {
    pub time: String,
    pub who: String,
    pub text: String,
    pub warn: &'static str,
    pub state: String,
    pub number: u64,
    pub letter: u64,
    pub mine: bool,
    pub note: bool,
    pub day: String,
    pub fresh: bool,
    stale: bool,
    pub id: String,
    pub edited: bool,
    pub named: bool,
    pub pinned: bool,
    pub kind: String,
    pub link: u64,
    pub reacts: Vec<(String, String)>,
    pub art: Option<RgbImage>,
    pub fine: Option<RgbImage>,
}

impl Entry {
    fn waiting(&self) -> bool {
        self.state == "waiting" || self.state == WAITS
    }

    fn fixed(&self) -> bool {
        self.id.is_empty() || (self.id.contains(' ') && self.warn != "not encrypted")
    }

    fn news(&self) -> bool {
        !self.mine && (!self.note || self.text.starts_with("missed call") || self.text.starts_with("tried to call you"))
    }
}

#[derive(Default)]
pub struct Chat {
    pub name: String,
    pub group: bool,
    pub public: bool,
    pub lines: Vec<Entry>,
    pub unread: usize,
    pub mark: Option<usize>,
    pub scroll: usize,
    pub pick: Option<usize>,
    pub muted: bool,
    pub names: bool,
    pub called: usize,
    pub pin: u64,
    draft: Vec<char>,
}

pub struct Key {
    pub who: String,
    pub state: String,
    pub old: bool,
    pub print: String,
}

pub struct Keys {
    pub who: String,
    pub list: Vec<Key>,
    pub at: usize,
    pub ask: Option<Ask>,
    pub letters: bool,
}

pub struct Ask {
    pub groups: [usize; 2],
    pub typed: String,
    pub wrong: &'static str,
}

pub struct View {
    pub name: String,
    pub text: String,
    pub image: Option<RgbImage>,
    pub at: usize,
    pub high: usize,
}

pub struct Page {
    pub at: usize,
    pub typing: Option<Vec<char>>,
    pub choice: Option<usize>,
}

#[derive(Default, Clone, Copy, PartialEq)]
pub enum Route {
    #[default]
    I2p,
    Direct,
    Relay,
    Open,
}

impl Route {
    pub fn name(self) -> &'static str {
        match self {
            Route::I2p => "over i2p",
            Route::Direct => "directly",
            Route::Relay => "over your server's relay",
            Route::Open => "looking for a relay",
        }
    }
}

#[derive(Default)]
pub struct Call {
    pub who: String,
    pub what: String,
    pub route: Route,
    pub seconds: u64,
    pub mic: bool,
    pub voice: bool,
    pub lost: u8,
    pub you: VecDeque<u8>,
    pub them: VecDeque<u8>,
}

#[derive(Default)]
pub struct Record {
    pub who: String,
    pub state: String,
    pub seconds: u64,
    pub wave: VecDeque<u8>,
}

#[derive(Default)]
pub struct Sheet {
    pub title: String,
    pub ask: String,
    pub about: String,
    pub at: usize,
    pub list: Vec<Item>,
}

pub type Item = (Cow<'static, str>, Cow<'static, str>, String);

fn item(name: impl Into<Cow<'static, str>>, about: impl Into<Cow<'static, str>>, line: impl Into<String>) -> Item {
    (name.into(), about.into(), line.into())
}

const FACES: &[(&str, &str)] = &[("👍", "yes"), ("❤", "love it"), ("😂", "funny"), ("😮", "wow"), ("😢", "sad"), ("🎉", "congratulations")];

fn spell(code: KeyCode, with: KeyModifiers) -> String {
    let name = match code {
        KeyCode::Char(' ') => "space".into(),
        KeyCode::Char(c) => c.to_string(),
        KeyCode::F(n) => format!("f{n}"),
        _ => match NAMED.iter().find(|k| k.1 == code) {
            Some(k) => k.0.into(),
            None => return String::new(),
        },
    };
    let sign = |on, s| if with.contains(on) { s } else { "" };
    format!("{}{}{name}", sign(KeyModifiers::CONTROL, "ctrl+"), sign(KeyModifiers::ALT, "alt+"))
}

const NAMED: &[(&str, KeyCode)] = &[
    ("up", KeyCode::Up),
    ("down", KeyCode::Down),
    ("left", KeyCode::Left),
    ("right", KeyCode::Right),
    ("tab", KeyCode::Tab),
    ("home", KeyCode::Home),
    ("end", KeyCode::End),
    ("pageup", KeyCode::PageUp),
    ("pagedown", KeyCode::PageDown),
    ("insert", KeyCode::Insert),
    ("delete", KeyCode::Delete),
];

fn unspell(s: &str) -> Option<(KeyCode, KeyModifiers)> {
    let (mut with, mut rest) = (KeyModifiers::NONE, s);
    for (name, sign) in [("ctrl+", KeyModifiers::CONTROL), ("alt+", KeyModifiers::ALT)] {
        if let Some(r) = rest.strip_prefix(name) {
            (with, rest) = (with | sign, r);
        }
    }
    let mut letters = rest.chars();
    let code = match (letters.next()?, letters.next()) {
        (c, None) if c != '|' => KeyCode::Char(c),
        ('f', Some('1'..='9')) => KeyCode::F(rest[1..].parse().ok().filter(|n| *n < 13)?),
        _ if rest == "space" => KeyCode::Char(' '),
        _ => NAMED.iter().find(|k| k.0 == rest)?.1,
    };
    Some((code, with))
}

pub fn blank(c: char) -> bool {
    c.is_control() || matches!(c, '\u{2028}'..='\u{202e}' | '\u{2066}'..='\u{2069}')
}

type Drawn = ((u16, u16), usize, Vec<(String, Rect)>);

#[derive(Default)]
pub struct Stream {
    pub what: String,
    pub hear: String,
    pub kind: usize,
    pub high: usize,
    pub rate: usize,
    pub much: usize,
    pub sound: usize,
    pub loud: usize,
}

pub struct App<W: Write = UnixStream> {
    pub out: W,
    pub me: String,
    pub status: String,
    pub waiting: usize,
    pub chats: Vec<Chat>,
    pub at: usize,
    pub input: Vec<char>,
    pub cursor: usize,
    pub mode: Mode,
    pub find: String,
    pub size: (draw::Fit, usize),
    pub point: Option<Position>,
    pub quit: bool,
    pub theme: usize,
    pub names: HashMap<String, String>,
    pub pictures: HashMap<String, Vec<u8>>,
    pub tiny: HashMap<String, RgbImage>,
    pub pixels: Option<File>,
    pub spot: Option<Rect>,
    pub ring: Option<Rect>,
    pub rows: (Rect, usize, u16),
    pub buttons: Vec<(Rect, String)>,
    pub seen: (Rect, Vec<(usize, Range<usize>)>),
    pub hold: Option<[(usize, usize, usize); 2]>,
    pub call: Option<Call>,
    pub record: Option<Record>,
    carry: (u64, String),
    aliases: HashMap<String, String>,
    pub share: String,
    pub stream: Stream,
    pub sheet: Option<Sheet>,
    pub known: HashSet<String>,
    sounds: Vec<[String; 3]>,
    pub links: Vec<(Rect, String)>,
    pub keys: Option<Keys>,
    pub view: Option<View>,
    pub beside: Option<usize>,
    pub flip: bool,
    pub other: Rect,
    pub asking: Vec<Chat>,
    pub closed: Vec<Chat>,
    pub way: Option<Way>,
    pub cell: (u16, u16),
    pub arts: Vec<(Rect, u64)>,
    pub faces: Vec<(Rect, String)>,
    placed: Vec<Option<(Rect, String)>>,
    uncovered: bool,
    pub ink: String,
    pub dirty: bool,
    drawn: Drawn,
    before: usize,
    kinds: Vec<[String; 3]>,
    accounts: Vec<(String, bool)>,
    pub pick: usize,
    pub page: Option<Page>,
    pub bell: bool,
    pub locked: bool,
    filming: bool,
    second: bool,
    pub edit: Option<(String, Vec<char>)>,
    pub answer: Option<(String, String, String)>,
    pub blocked: HashSet<String>,
    next: (String, String, String, u64),
    pub timers: HashMap<String, String>,
    pub bare: HashMap<String, char>,
    pub listed: BTreeMap<String, bool>,
    set: HashMap<String, String>,
    called: HashMap<String, String>,
    met: HashMap<String, String>,
    twins: HashSet<String>,
    rung: Option<Instant>,
    shown: Option<(String, Rect)>,
    looked: HashSet<String>,
    pub focus: bool,
    past: Vec<String>,
    back: usize,
}

pub fn short(jid: &str) -> &str {
    jid.split('@').next().unwrap_or(jid)
}

fn real(path: &str) -> String {
    match path.strip_prefix("~/") {
        Some(rest) => format!("{}/{rest}", std::env::var("HOME").unwrap_or_default()),
        None => path.into(),
    }
}

fn address(s: &str) -> bool {
    s.split_once('@').is_some_and(|(a, b)| !a.is_empty() && !b.is_empty() && !a.contains(':') && !s.contains('/'))
}

fn unescape(s: &str) -> Option<String> {
    let (raw, mut out, mut i) = (s.as_bytes(), Vec::new(), 0);
    while i < raw.len() {
        let code = (raw[i] == b'%').then(|| s.get(i + 1..i + 3)).flatten().and_then(|h| u8::from_str_radix(h, 16).ok());
        out.push(code.unwrap_or(raw[i]));
        i += if code.is_some() { 3 } else { 1 };
    }
    String::from_utf8(out).ok()
}

fn invite(s: &str) -> Option<(String, String, bool)> {
    let rest = s.get(..5).filter(|p| p.eq_ignore_ascii_case("xmpp:")).map(|_| &s[5..])?;
    let (who, query) = rest.split_once('?').unwrap_or((rest, ""));
    let who = unescape(who.trim_start_matches('/'))?;
    let who = who.split('/').next().unwrap_or("").to_lowercase();
    let fine = address(&who) && who.bytes().all(|c| c.is_ascii_graphic());
    let keys: Vec<&str> = query.split(';').filter(|p| p.starts_with("omemo-") && p.bytes().all(|c| c.is_ascii_graphic())).collect();
    fine.then(|| (who, keys.join(";"), query.split(';').any(|p| p == "join")))
}

fn apart(a: &[u8], b: &[u8]) -> usize {
    let mut row: Vec<usize> = (0..=b.len()).collect();
    for (i, x) in a.iter().enumerate() {
        let mut old = std::mem::replace(&mut row[0], i + 1);
        for (j, y) in b.iter().enumerate() {
            let new = (old + (x != y) as usize).min(row[j] + 1).min(row[j + 1] + 1);
            old = std::mem::replace(&mut row[j + 1], new);
        }
    }
    row[b.len()]
}

fn meant(cmd: &str) -> Option<&'static str> {
    if let Some(w) = WORDS.iter().find(|w| w.0 == cmd) {
        return Some(w.1);
    }
    let near = COMMANDS.iter().map(|c| (apart(&cmd.as_bytes()[..cmd.len().min(32)], c.0.as_bytes()), c.0)).min_by_key(|c| c.0)?;
    let start = COMMANDS.iter().find(|c| cmd.len() > 2 && c.0.starts_with(cmd)).map(|c| c.0);
    start.or((near.0 <= 2.min((cmd.len() - 1) / 2)).then_some(near.1))
}

fn dropped(s: &str) -> Option<String> {
    let s = s.trim();
    let path = if let Some(url) = s.strip_prefix("file://") {
        unescape(url)?
    } else if let Some(inner) = s.strip_prefix('\'').and_then(|s| s.strip_suffix('\'')) {
        inner.into()
    } else if std::path::Path::new(s).is_file() {
        s.into()
    } else {
        s.replace('\\', "")
    };
    let fine = path.starts_with('/') && !path.ends_with(' ') && !path.chars().any(char::is_control);
    (fine && std::path::Path::new(&path).is_file()).then_some(path)
}

impl<W: Write> App<W> {
    pub fn new(out: W) -> Self {
        App {
            out,
            me: String::new(),
            status: String::new(),
            waiting: 0,
            chats: vec![Chat { name: HOME.into(), ..Default::default() }],
            at: 0,
            input: Vec::new(),
            cursor: 0,
            mode: Mode::Insert,
            find: String::new(),
            size: Default::default(),
            point: None,
            quit: false,
            theme: 0,
            names: HashMap::new(),
            pictures: HashMap::new(),
            tiny: HashMap::new(),
            pixels: None,
            spot: None,
            ring: None,
            rows: (Rect::ZERO, 0, 1),
            buttons: Vec::new(),
            seen: (Rect::ZERO, Vec::new()),
            hold: None,
            call: None,
            record: None,
            carry: Default::default(),
            aliases: HashMap::new(),
            share: String::new(),
            stream: Stream::default(),
            sheet: None,
            known: HashSet::new(),
            sounds: Vec::new(),
            links: Vec::new(),
            keys: None,
            view: None,
            beside: None,
            flip: false,
            other: Rect::ZERO,
            asking: Vec::new(),
            closed: Vec::new(),
            way: None,
            cell: (8, 16),
            arts: Vec::new(),
            faces: Vec::new(),
            placed: vec![None; SLOTS],
            uncovered: false,
            ink: String::new(),
            dirty: false,
            drawn: Default::default(),
            before: 0,
            kinds: Vec::new(),
            accounts: Vec::new(),
            pick: 0,
            page: None,
            bell: false,
            locked: false,
            filming: false,
            second: false,
            edit: None,
            answer: None,
            blocked: HashSet::new(),
            next: Default::default(),
            timers: HashMap::new(),
            bare: HashMap::new(),
            listed: BTreeMap::new(),
            set: HashMap::new(),
            called: HashMap::new(),
            met: HashMap::new(),
            twins: HashSet::new(),
            rung: None,
            shown: None,
            looked: HashSet::new(),
            focus: true,
            past: Vec::new(),
            back: 0,
        }
    }

    pub fn farewell(&self) -> Vec<String> {
        let all = &self.chats[0].lines;
        all[all.len().saturating_sub(3)..].iter().map(|l| l.text.clone()).collect()
    }

    pub fn name<'a>(&'a self, jid: &'a str) -> &'a str {
        let plain = if self.twins.contains(&short(jid).to_lowercase()) { jid } else { short(jid) };
        self.names.get(jid).or(self.called.get(jid)).map_or(plain, |n| n)
    }

    fn meet(&mut self, jid: &str) {
        let low = short(jid).to_lowercase();
        self.called.retain(|w, n| w == jid || n.to_lowercase() != low);
        match self.met.get(&low) {
            Some(old) if old != jid => {
                self.twins.insert(low);
            }
            Some(_) => {}
            None => {
                self.met.insert(low, jid.into());
            }
        }
    }

    pub fn choices(&self, key: &str) -> Vec<String> {
        if matches!(key, "microphone" | "speakers") {
            let mine = self.sounds.iter().filter(|s| s[0] == key).map(|s| s[1].clone());
            return std::iter::once(String::new()).chain(mine).collect();
        }
        Self::fixed(key).into_iter().map(String::from).collect()
    }

    pub fn sound(&self, key: &str) -> &str {
        let now = self.option(key);
        let found = self.sounds.iter().find(|s| s[0] == key && s[1] == now);
        found.map_or(if now.is_empty() { "system default" } else { "not connected, the default is used" }, |s| &s[2])
    }

    fn fixed(key: &str) -> Vec<&'static str> {
        match key {
            "theme" => THEMES.iter().map(|t| t.name).collect(),
            "accent" => std::iter::once("theme").chain(ACCENTS.iter().map(|a| a.0)).collect(),
            _ => SETTINGS.iter().find(|s| s.0 == key).map_or(Vec::new(), |s| s.2.to_vec()),
        }
    }

    pub fn option(&self, key: &str) -> &str {
        let value = self.set.get(key).map_or("", |s| s);
        let all = Self::fixed(key);
        if all.is_empty() || all.contains(&value) { value } else { all[0] }
    }

    pub fn patience(&self) -> Option<u64> {
        let minutes = match self.option("lock") {
            "5 minutes" => 5,
            "15 minutes" => 15,
            "1 hour" => 60,
            _ => return None,
        };
        (self.call.is_none() && self.record.as_ref().is_none_or(|r| r.state == "kept")).then_some(minutes * 60)
    }

    pub fn lock(&mut self) {
        self.focus = true;
        self.hold = None;
        self.again();
        let (second, filming) = (std::mem::take(&mut self.second), std::mem::take(&mut self.filming));
        self.tell(if second { "/second" } else if filming { "/screen ask" } else { "/lock" });
    }

    fn change(&mut self, key: &str, value: &str) {
        self.tell(&format!("/set {key} {value}"));
        self.core(&format!("o\t{key}\t{value}"));
    }

    pub fn sharp(&self) -> bool {
        self.way.is_some() || self.option("sharp") == "on"
    }

    fn portray(&mut self, who: &str, image: Option<RgbImage>) {
        self.tiny.remove(who);
        self.pictures.remove(who);
        if let Some(p) = image {
            self.tiny.insert(who.into(), picture::fit(&p, SMALL.0 as u32, SMALL.1 as u32 * 2));
            self.pictures.insert(who.into(), p.into_raw());
        }
        self.placed.iter_mut().flatten().filter(|f| f.1 == who).for_each(|f| f.1.clear());
        self.shown = None;
        self.drawn.0 = (0, 0);
    }

    fn portrait(&self, who: &str) -> Option<RgbImage> {
        RgbImage::from_raw(picture::SHOWN, picture::SHOWN, self.pictures.get(who)?.clone())
    }

    fn again(&mut self) {
        self.placed.iter_mut().flatten().for_each(|f| f.1.clear());
        self.shown = None;
        self.drawn.0 = (0, 0);
    }

    fn caller(&self) -> Option<(&String, Rect)> {
        Some((&self.call.as_ref()?.who, self.ring?))
    }

    fn sketch(&mut self, way: Way) {
        let big = self.view.as_ref().and_then(|v| Some((v.name.clone(), v.image.clone()?)));
        let who = if self.page.is_some() { &self.me } else { &self.chats[self.at].name };
        let who = big.as_ref().map_or(who, |b| &b.0).clone();
        let mut all: Vec<(String, Rect)> = self.spot.map(|r| (who.clone(), r)).into_iter().collect();
        all.extend(self.arts.iter().map(|a| (format!("\x01{}", a.1), a.0)));
        all.extend(self.faces.iter().map(|f| (format!("\x03{}", f.1), f.0)));
        all.extend(self.caller().map(|(who, r)| (format!("\x02{who}"), r)));
        let want = (self.cell, self.theme, all);
        if want == self.drawn || (want.2.is_empty() && self.drawn.2.is_empty()) {
            return;
        }
        if !self.drawn.2.is_empty() {
            match way {
                Way::Kitty => self.ink += picture::FORGET,
                Way::Sixel => self.dirty = true,
            }
        }
        for (key, r) in &want.2 {
            let link = key.strip_prefix('\x01').and_then(|n| n.parse::<u64>().ok());
            let caller = key.strip_prefix('\x02');
            let small = key.strip_prefix('\x03').and_then(|who| self.portrait(who));
            let image = match (link, &big) {
                _ if small.is_some() => small.map(|p| picture::fit(&p, r.width as u32 * self.cell.0 as u32, r.height as u32 * self.cell.1 as u32)),
                _ if caller.is_some() => caller.and_then(|who| self.portrait(who)),
                (Some(n), _) => self.chats.iter().flat_map(|c| &c.lines).find(|l| l.link == n).and_then(|l| l.fine.clone()),
                (_, Some(b)) => Some(b.1.clone()),
                _ => self.portrait(key),
            };
            if let Some(image) = image {
                self.ink += &picture::paint(way, &image, *r, self.cell);
            }
        }
        self.drawn = want;
    }

    fn pin(&mut self) -> bool {
        let mut drew = false;
        let want = if self.option("sharp") == "on" { self.faces.clone() } else { Vec::new() };
        let gone = |f: &Option<(Rect, String)>| f.as_ref().is_some_and(|f| !want.contains(f));
        let mut stale: Vec<usize> = (0..SLOTS).filter(|&n| gone(&self.placed[n])).collect();
        for one in want {
            let (r, who) = &one;
            if self.placed.iter().flatten().any(|f| *f == one) {
                continue;
            }
            let Some(n) = self.placed.iter().position(Option::is_none).or_else(|| stale.pop()) else { break };
            let small = self.portrait(who).map(|p| picture::fit(&p, picture::FACE, picture::FACE));
            let at = (picture::BIG * picture::BIG + n as u32 * picture::FACE * picture::FACE) as u64 * 3;
            if small.zip(self.pixels.as_ref()).is_some_and(|(p, out)| out.write_all_at(p.as_raw(), at).is_ok()) {
                self.tell(&format!("/face {n} {} {} {} {}", r.x, r.y, r.width, r.height));
                self.placed[n] = Some(one);
                drew = true;
            }
        }
        for n in stale {
            self.tell(&format!("/face {n}"));
            self.placed[n] = None;
        }
        drew
    }

    fn glimpse(&mut self) {
        let c = &self.chats[self.at];
        if c.public || self.option("pictures") != "on" {
            return;
        }
        let lines = self.seen.1.iter().filter_map(|s| c.lines.get(s.0)).filter(|l| !l.note);
        let all: Vec<String> = lines.map(|l| if l.mine { &self.me } else { &l.who }).filter(|w| !self.blocked.contains(*w)).cloned().collect();
        for who in all {
            if !self.looked.contains(&who) {
                self.look(&who);
            }
        }
    }

    pub fn place(&mut self) {
        self.glimpse();
        if let Some(way) = self.way {
            return self.sketch(way);
        }
        let back = std::mem::take(&mut self.uncovered) && (self.shown.is_some() || self.placed.iter().any(Option::is_some));
        if self.pin() | self.post() | back {
            self.tell("/face");
        }
    }

    fn post(&mut self) -> bool {
        let caller = self.caller();
        let big = self.view.as_ref().filter(|_| caller.is_none()).and_then(|v| Some((&v.name, v.image.as_ref()?)));
        let who = if self.page.is_some() { &self.me } else { &self.chats[self.at].name };
        let who = caller.map_or(big.map_or(who, |b| b.0), |c| c.0);
        let want = self.ring.or(self.spot).map(|r| (who.clone(), r));
        if want == self.shown {
            return false;
        }
        let side = (picture::SHOWN, picture::SHOWN);
        let raw = big.map_or(self.pictures.get(who).map(|p| (p, side)), |b| Some((b.1.as_raw(), b.1.dimensions())));
        match (&want, raw, &self.pixels) {
            (Some((_, r)), Some((p, (w, h))), Some(out)) if out.write_all_at(p, 0).is_ok() => {
                let s = format!("/show {} {} {} {} {w} {h}", r.x, r.y, r.width, r.height);
                self.tell(&s);
            }
            _ => self.tell("/show"),
        }
        self.shown = want;
        self.shown.is_some()
    }

    fn miss(&mut self, who: &str) {
        if self.looked.contains(who) && !self.pictures.contains_key(who) {
            self.look(who);
        }
    }

    fn look(&mut self, who: &str) {
        self.looked.insert(who.into());
        self.tell(&format!("/look {who}"));
    }

    fn tell(&mut self, s: &str) {
        let _ = writeln!(self.out, "{s}");
    }

    fn open(&mut self, name: &str, group: bool) -> usize {
        let at = self.chats.iter().position(|c| c.name == name).unwrap_or(self.chats.len());
        if at == self.chats.len() {
            self.meet(name);
            let old = self.closed.iter().position(|c| c.name == name).map(|i| self.closed.remove(i));
            if old.is_some() {
                self.tell(&format!("/reopen {name}"));
            }
            self.chats.push(old.unwrap_or_else(|| Chat { name: name.into(), ..Default::default() }));
        }
        self.chats[at].group |= group;
        if self.chats[at].pin == 0 {
            return at;
        }
        self.settle();
        self.chats.iter().position(|c| c.name == name).unwrap_or(0)
    }

    fn settle(&mut self) {
        let old = [Some(self.at), Some(self.before), self.beside].map(|i| i.and_then(|i| self.chats.get(i)).map(|c| c.name.clone()));
        self.chats[1..].sort_by_key(|c| (c.pin == 0, c.pin));
        let [at, before, beside] = old.map(|n| self.chats.iter().position(|c| Some(&c.name) == n.as_ref()));
        (self.at, self.before, self.beside) = (at.unwrap_or(0), before.unwrap_or(0), beside);
    }

    pub fn mine(&self, c: &Chat) -> Vec<&str> {
        match c.public {
            true => self.aliases.get(&c.name).map(|n| n.as_str()).into_iter().collect(),
            false => vec![short(&self.me), self.option("nick")],
        }
    }

    fn pinned(&mut self) {
        let Some(l) = self.wanted(|l| !l.note && !l.id.is_empty() && !l.waiting()) else {
            self.status = "there is no message to pin here".into();
            return;
        };
        let (who, mine, id, on) = (l.who.clone(), l.mine, l.id.clone(), !l.pinned);
        let c = &mut self.chats[self.at];
        for l in c.lines.iter_mut().filter(|l| l.id == id && l.mine == mine && l.who == who) {
            l.pinned = on;
        }
        let from = if who == c.name { "" } else { &who };
        let s = format!("{} {}\t{from}\t{}\t{id}", if on { "/mark" } else { "/unmark" }, c.name, mine as u8);
        self.tell(&s);
        self.status = match on {
            true if self.option("history") == "off" => "pinned until you quit, messages are not saved",
            true => "pinned, only you see that",
            false => "not pinned anymore",
        }
        .into();
    }

    fn pins(&mut self) {
        let c = &self.chats[self.at];
        let show = |l: &Entry| {
            let who = if l.mine { "you" } else { self.name(&l.who) };
            item(who.to_string(), l.text.replace('\x0b', " "), format!("hit! {}\t{}", c.name, l.id))
        };
        let list: Vec<Item> = c.lines.iter().rev().filter(|l| l.pinned).map(show).collect();
        match list.is_empty() {
            true => self.status = "nothing is pinned in this chat. right click a message, or p".into(),
            false => self.sheet = Some(Sheet { title: "pinned messages".into(), list, ..Default::default() }),
        }
    }

    fn forward(&mut self, to: &str) {
        let Some(l) = self.wanted(|l| !l.note && !l.waiting() && l.state != "not sent") else {
            self.status = "there is no message to forward here".into();
            return;
        };
        if l.link == 0 && (l.text.len() > FORWARD || l.text.ends_with(CUT)) {
            self.status = "not forwarded, this message is too long".into();
            return;
        }
        self.carry = (l.link, l.text.clone());
        let to = to.to_ascii_lowercase();
        if self.chats.iter().skip(1).any(|c| c.name == to) {
            return self.carry(&to, false);
        } else if !to.is_empty() {
            self.status = format!("no chat with {to} in your list, open it first");
            return;
        }
        let all = self.chats.iter().skip(1).map(|c| item(self.name(&c.name).to_string(), c.name.clone(), format!("carry {}", c.name)));
        self.sheet = Some(Sheet { title: "forward to".into(), list: all.collect(), ..Default::default() });
    }

    fn carry(&mut self, to: &str, sure: bool) {
        let name = self.name(to).to_string();
        let open = self.bare.get(to) == Some(&'2') || self.chats.iter().any(|c| c.name == to && c.public);
        let (link, text) = &self.carry;
        let s = match link {
            0 if open && !sure => {
                let ask = format!("forward it to {name} without encryption?");
                let about = "that chat is not encrypted, others can read it there".into();
                let list = vec![item("not now", "", "keep"), item("forward anyway", "", format!("carry! {to}"))];
                self.sheet = Some(Sheet { title: "no encryption".into(), ask, about, at: 0, list });
                return;
            }
            0 => format!("{to} {text}"),
            _ if open => {
                self.status = format!("not forwarded, the chat with {name} is not encrypted and the key of the file would be readable");
                return;
            }
            n => format!("/forward {to} {n}"),
        };
        self.tell(&s);
        self.status = format!("forwarded to {name}");
    }

    fn shut(&mut self, at: usize) -> Chat {
        self.go(0);
        (self.beside, self.before) = (None, 0);
        self.chats.remove(at)
    }

    fn part(&mut self, line: &str) {
        let asked: usize = self.asking.iter().map(|c| c.lines.len()).sum();
        let new = asked + self.chats.iter().skip(1).map(|c| c.unread).sum::<usize>();
        if self.record.is_some() {
            let about = "leaving throws it away. /record sends it".into();
            let list = vec![item("stay", "", "keep"), item("leave", "", line)];
            self.sheet = Some(Sheet { title: "leave now?".into(), ask: "your voice message was not sent yet".into(), about, at: 0, list });
            return;
        }
        if new == 0 || self.option("history") != "off" {
            return self.act(line);
        }
        let ask = format!("you haven't read {new} message{}", if new == 1 { "" } else { "s" });
        let about = "clove doesn't keep messages, so what you leave now is gone.\n/settings can change that".into();
        let list = vec![item("stay", "", "keep"), item("leave", "", line)];
        self.sheet = Some(Sheet { title: "leave now?".into(), ask, about, at: 0, list });
    }

    fn hunt(&mut self, words: &str) {
        let want = words.to_lowercase();
        let mut all = Vec::new();
        for c in self.chats.iter().skip(1).chain(&self.closed) {
            for l in c.lines.iter().filter(|l| !l.note && !l.id.is_empty()) {
                let text = l.text.replace('\x0b', " ");
                let low = text.to_lowercase();
                let Some(at) = low.find(&want) else { continue };
                let from = low[..at].chars().count().saturating_sub(12);
                let cut = if from > 0 { "..." } else { "" };
                let day = l.day.chars().take(5).collect::<String>();
                let about = format!("{day} {}  {cut}{}", l.time, text.chars().skip(from).collect::<String>());
                all.push(((draw::date(&l.day), l.time.clone()), item(self.name(&c.name).to_string(), about, format!("hit {}\t{}", c.name, l.id))));
            }
        }
        if want.is_empty() || all.is_empty() {
            self.status = if want.is_empty() { "use: /find words".into() } else { format!("no \"{words}\" in your chats") };
            return;
        }
        all.sort_by(|a, b| b.0.cmp(&a.0));
        self.status = format!("{} found, the newest first", all.len());
        all.truncate(FOUND);
        self.find = words.into();
        self.sheet = Some(Sheet { title: "found".into(), list: all.into_iter().map(|a| a.1).collect(), ..Default::default() });
    }

    fn reveal(&mut self, name: &str, id: &str, pinned: bool) {
        let at = self.open(name, false);
        self.go(at);
        let (width, high) = self.size;
        let c = &mut self.chats[at];
        let Some(p) = c.lines.iter().position(|l| l.id == id && (l.pinned || !pinned)).filter(|_| width.width > 0) else { return };
        c.pick = Some(p);
        c.scroll = (draw::total(c, width) - draw::tops(c, width)[p]).saturating_sub(high / 2 + 1);
        self.mode = Mode::Normal;
    }

    fn letter(&mut self, at: usize, letter: u64) -> Option<&mut Entry> {
        self.chats[at].lines.iter_mut().rev().find(|l| l.letter == letter && letter > 0)
    }

    fn admit(&mut self, who: &str) -> Option<usize> {
        let i = self.asking.iter().position(|c| c.name == who)?;
        let c = self.asking.remove(i);
        let at = self.open(who, false);
        for l in c.lines {
            self.add(at, l, true);
        }
        Some(at)
    }

    fn requests(&mut self, who: &str) {
        let found = match who.is_empty() {
            true => self.asking.first().filter(|_| self.asking.len() == 1),
            false => self.asking.iter().find(|c| c.name == who),
        };
        let last = |c: &Chat, n: usize| c.lines[c.lines.len().saturating_sub(n)..].iter().map(|l| l.text.replace('\x0b', " ")).collect::<Vec<_>>();
        if let Some(c) = found {
            let list = vec![item("not now", "", "keep"), item("accept", "", format!("/accept {}", c.name)), item("block", "", format!("/block {}", c.name))];
            let said = last(c, 6).iter().map(|l| format!("> {l}\n")).collect::<String>();
            let about = format!("{said}\nthey only find out if you write back");
            self.sheet = Some(Sheet { title: "a stranger wrote to you".into(), ask: c.name.clone(), about, at: 0, list });
        } else if self.asking.is_empty() {
            self.status = "no message requests".into();
        } else {
            let list = self.asking.iter().map(|c| item(c.name.clone(), last(c, 1).join(""), format!("/requests {}", c.name))).collect();
            self.sheet = Some(Sheet { title: "message requests".into(), list, ..Default::default() });
        }
    }

    fn prune(&mut self, old: impl Fn(&str, &Entry) -> bool) {
        for c in self.asking.iter_mut().chain(&mut self.closed) {
            c.lines.retain(|l| !old(&c.name, l));
        }
        self.asking.retain(|c| !c.lines.is_empty());
        for (at, c) in self.chats.iter_mut().enumerate() {
            let gone: Vec<bool> = c.lines.iter().map(|l| old(&c.name, l)).collect();
            if !gone.contains(&true) {
                continue;
            }
            let before = |n: usize| n - gone[..n.min(gone.len())].iter().filter(|g| **g).count();
            c.mark = c.mark.map(before).filter(|m| *m > 0);
            c.pick = c.pick.filter(|p| !gone[*p]).map(before);
            let new = (0..c.lines.len()).rev().filter(|&i| c.lines[i].news()).take(c.unread);
            c.unread -= new.filter(|&i| gone[i]).count();
            let left = (0..c.lines.len()).rev().filter(|&i| c.lines[i].news() && !gone[i]).take(c.unread);
            c.called = left.filter(|&i| c.lines[i].named).count();
            self.hold = None;
            if at == self.at && self.edit.as_ref().is_some_and(|e| c.lines.iter().zip(&gone).any(|(l, g)| *g && l.mine && l.id == e.0)) {
                (self.input, self.cursor) = (self.edit.take().map(|e| e.1).unwrap_or_default(), 0);
            }
            let mut keep = gone.iter().map(|g| !g);
            c.lines.retain(|_| keep.next().unwrap_or(true));
            let mut last = String::new();
            for l in c.lines.iter_mut().filter(|l| !l.day.is_empty()) {
                l.fresh = l.day != last;
                last.clone_from(&l.day);
            }
        }
    }

    fn read(&mut self) {
        let c = &mut self.chats[self.at];
        if c.unread == 0 || !self.focus {
            return;
        }
        (c.unread, c.called) = (0, 0);
        if self.at > 0 {
            let s = format!("/seen {}", c.name);
            self.tell(&s);
        }
    }

    pub fn go(&mut self, at: usize) {
        if at >= self.chats.len() || at == self.at {
            return;
        }
        self.stop_edit();
        self.hold = None;
        if self.beside == Some(at) {
            (self.beside, self.flip) = (Some(self.at), !self.flip);
        }
        self.before = self.at;
        let old = &mut self.chats[self.at];
        old.mark = None;
        old.pick = None;
        old.draft = std::mem::take(&mut self.input);
        self.at = at;
        let c = &mut self.chats[at];
        c.scroll = 0;
        self.input = std::mem::take(&mut c.draft);
        self.cursor = self.input.len();
        if c.unread > 0 {
            let mut new = (0..c.lines.len()).rev().filter(|&i| c.lines[i].news());
            c.mark = new.nth(c.unread - 1).or(Some(0));
        }
        c.unread = c.unread.max(1);
        self.read();
        let c = &self.chats[at];
        if at > 0 && !c.group && !self.looked.contains(&c.name) {
            let who = c.name.clone();
            self.look(&who);
        }
    }

    fn add(&mut self, at: usize, mut line: Entry, old: bool) {
        if let Some((day, time)) = line.time.rsplit_once(' ') {
            (line.day, line.time) = (day.into(), time.into());
        }
        let c = &mut self.chats[at];
        let last = c.lines.iter().rev().find(|l| !l.day.is_empty());
        line.fresh = !line.day.is_empty() && last.is_none_or(|l| l.day != line.day);
        let counts = line.news() && !old;
        if counts && (at != self.at || !self.focus) {
            if at == self.at && c.unread == 0 {
                c.mark = Some(c.lines.len());
            }
        }
        if line.mine {
            c.mark = None;
            c.scroll = 0;
        }
        let named = line.named;
        let held = c.scroll > 0 && self.size.0.width > 0 && !line.mine;
        c.lines.push(line);
        if held {
            c.scroll += draw::height(c, c.lines.len() - 1, self.size.0);
        }
        if c.lines.len() > KEEP {
            c.lines.remove(0);
            self.hold = None;
            c.mark = c.mark.map(|m| m.saturating_sub(1));
            c.pick = c.pick.and_then(|p| p.checked_sub(1));
        }
        if counts {
            c.unread += 1;
            c.called += named as usize;
            let first = named && c.called == 1;
            if if c.muted { first && c.names } else { first || c.unread == 1 } {
                self.ring(false);
            }
            if at == self.at {
                self.read();
            }
        }
    }

    pub fn ringing(&self) -> bool {
        self.call.as_ref().is_some_and(|c| c.what == "ringing")
    }

    fn ring(&mut self, call: bool) {
        self.bell |= call;
        if !self.focus && (call || self.option("notify") == "on") {
            self.bell = true;
            self.tell(if call { "/ring call" } else { "/ring" });
        }
    }

    fn say(&mut self, text: &str) {
        if self.page.is_some() {
            self.status = text.into();
        }
        let line = Entry { text: text.into(), note: true, ..Default::default() };
        self.add(self.at, line, false);
    }

    pub fn core(&mut self, s: &str) {
        let p: Vec<&str> = s.split('\t').collect();
        match p[..] {
            ["i", me] => self.me = me.into(),
            ["a", who, name] => {
                self.names.insert(who.into(), name.into());
            }
            ["u", who, how] => {
                for c in self.chats.iter_mut().filter(|c| c.name == who) {
                    (c.muted, c.names) = (true, how == "2");
                }
            }
            ["#", who, name] => {
                self.aliases.insert(who.into(), name.into());
            }
            ["^", who, n] => {
                for c in self.chats.iter_mut().chain(&mut self.closed).filter(|c| c.name == who) {
                    c.pin = n.parse().unwrap_or(0);
                }
                self.settle();
            }
            ["&", who, state, seconds, level] => {
                let mut r = self.record.take().filter(|r| r.who == who).unwrap_or_default();
                if state.is_empty() {
                    return;
                }
                (r.who, r.state, r.seconds) = (who.into(), state.into(), seconds.parse().unwrap_or(0));
                r.wave.push_back(level.parse().unwrap_or(0).min(7));
                if r.wave.len() > WAVE {
                    r.wave.pop_front();
                }
                self.record = Some(r);
            }
            ["b", who, name] => {
                let name: String = name.trim().chars().take(64).collect();
                let low = name.to_lowercase();
                let taken = low == "you"
                    || self.called.iter().any(|(w, n)| w != who && n.to_lowercase() == low)
                    || self.met.get(&low).is_some_and(|w| w != who)
                    || self.chats.iter().any(|c| c.name != who && self.name(&c.name).to_lowercase() == low);
                match name.is_empty() || taken {
                    true => self.called.remove(who),
                    false => self.called.insert(who.into(), name),
                };
            }
            ["o", key, value] => {
                self.set.insert(key.into(), value.into());
                self.theme = self.saved();
            }
            ["p", who, image] => {
                self.portray(who, picture::load(&picture::unbase64(image), 2048, picture::SHOWN));
            }
            ["k", who, state, old, print] => {
                let Some(keys) = &mut self.keys else { return };
                let key = Key { who: who.into(), state: state.into(), old: old != "0", print: print.into() };
                match keys.list.iter_mut().find(|k| k.print == print && k.who == who) {
                    Some(k) => *k = key,
                    None => {
                        let wanted = |k: &Key| k.who == keys.who && k.state == "not verified";
                        if wanted(&key) && keys.ask.is_none() && !keys.list.iter().any(wanted) {
                            keys.at = keys.list.len();
                        }
                        keys.list.push(key);
                    }
                }
            }
            ["g", who, on] => {
                match on == "1" {
                    true => self.known.insert(who.into()),
                    false => self.known.remove(who),
                };
                if on == "1" {
                    self.miss(who);
                }
                self.waits(who);
            }
            ["v", who, what, way, seconds, mic, voice, you, them, lost] => {
                let old = self.call.take();
                if what.is_empty() {
                    return;
                }
                let new = old.as_ref().is_none_or(|c| c.what != what);
                let mut call = old.filter(|c| c.who == who).unwrap_or_default();
                (call.who, call.what) = (who.into(), what.into());
                call.route = match way {
                    "1" => Route::Direct,
                    "2" => Route::Relay,
                    "3" => Route::Open,
                    _ => Route::I2p,
                };
                (call.mic, call.voice) = (mic == "1", voice == "1");
                (call.seconds, call.lost) = (seconds.parse().unwrap_or(0), lost.parse().unwrap_or(0));
                for (wave, now) in [(&mut call.you, you), (&mut call.them, them)] {
                    wave.push_back(now.parse().unwrap_or(0).min(7));
                    if wave.len() > WAVE {
                        wave.pop_front();
                    }
                }
                self.call = Some(call);
                if new && self.ringing() {
                    self.open(who, false);
                    self.ring(true);
                    self.rung = Some(Instant::now());
                }
            }
            ["$", who, state, what, hear, kind, high, rate, much, sound, loud] => {
                let new = self.share != state;
                self.share = state.into();
                let [kind, high, rate, much, sound, loud] = [kind, high, rate, much, sound, loud].map(|n| n.parse().unwrap_or(0));
                self.stream = Stream { what: what.into(), hear: hear.into(), kind, high, rate, much, sound, loud: loud.min(100) };
                if new && state == "offered" {
                    self.open(who, false);
                    self.ring(true);
                }
            }
            ["y", kind, name, about] => {
                self.sounds.retain(|s| s[0] != kind || s[1] != name);
                self.sounds.push([kind.into(), name.into(), about.into()]);
            }
            ["d", id, old, kind, link] => self.next = (id.into(), old.into(), kind.into(), link.parse().unwrap_or(0)),
            ["h", name, ends, how] => self.kinds.push([name.into(), ends.into(), how.into()]),
            ["@", name, on] => self.accounts.push((name.into(), on == "1")),
            ["t", kind, link, path] => self.show(kind, link.parse().unwrap_or(0), path),
            ["r", chat, who, mine, id, face] => {
                let face = face.replace('\x0b', " ");
                let who = if mine == "1" { "" } else if who.is_empty() { chat } else { who };
                let Some(c) = self.chats.iter_mut().chain(&mut self.closed).find(|c| c.name == chat) else { return };
                let Some(l) = c.lines.iter_mut().rev().find(|l| l.id == id) else { return };
                l.reacts.retain(|r| r.0 != who);
                if !face.is_empty() {
                    l.reacts.push((who.into(), face.clone()));
                }
                if l.mine && !who.is_empty() && !face.is_empty() {
                    self.status = format!("{} reacted {face}", self.name(who));
                }
            }
            ["?", who, on] => {
                let old = self.chats.iter().any(|c| c.name == who);
                if on != "1" {
                    self.admit(who);
                    self.miss(who);
                } else if old {
                    self.tell(&format!("/accept {who}"));
                } else if !self.asking.iter().any(|c| c.name == who) {
                    self.asking.push(Chat { name: who.into(), ..Default::default() });
                    self.status = format!("{who} is new and wrote to you, /requests");
                }
            }
            ["+", who, n] => {
                for c in self.chats.iter_mut().skip(1).filter(|c| c.name == who) {
                    c.unread = n.parse().unwrap_or(0).min(c.lines.iter().filter(|l| l.news()).count());
                    c.called = c.lines.iter().rev().filter(|l| l.news()).take(c.unread).filter(|l| l.named).count();
                }
            }
            ["-", who] => {
                if let Some(at) = self.chats.iter().skip(1).position(|c| c.name == who && c.unread == 0) {
                    let c = self.shut(at + 1);
                    self.closed.push(c);
                }
            }
            ["l", who, on] => {
                match on == "1" {
                    true => self.blocked.insert(who.into()),
                    false => self.blocked.remove(who),
                };
                self.asking.retain(|c| on != "1" || c.name != who);
            }
            ["z", edge] => {
                let sort = |day: &str, time: &str| day.split('.').rev().collect::<String>() + time;
                let Some((day, time)) = edge.split_once(' ') else { return };
                let edge = sort(day, time);
                self.prune(|_, l| !l.day.is_empty() && !l.waiting() && sort(&l.day, &l.time) < edge);
            }
            ["e", chat, who, mine, id] => {
                let who = if who.is_empty() { chat } else { who };
                self.prune(|c, l| c == chat && l.id == id && l.who == who && l.mine == (mine == "1"));
            }
            ["%", who, state] => {
                match state {
                    "0" => self.bare.remove(who),
                    _ => self.bare.insert(who.into(), state.chars().next().unwrap_or('1')),
                };
            }
            ["~"] => self.listed.clear(),
            ["~", who, state] => {
                match state {
                    "0" => self.listed.remove(who),
                    _ => self.listed.insert(who.into(), state == "2"),
                };
            }
            ["j", chat, time] => {
                self.timers.insert(chat.into(), time.into());
            }
            ["f"] => self.locked = false,
            ["w", n] => self.waiting = n.parse().unwrap_or(0),
            ["c", name, group] if name != self.me => {
                let at = self.open(name, group != "0");
                self.chats[at].public = group == "2";
                if group == "0" {
                    self.known.insert(name.into());
                    self.waits(name);
                }
            }
            ["c", ..] => {}
            ["m", time, chat, who, number, flags, letter, text] => {
                let flags: u8 = flags.parse().unwrap_or(0);
                let mine = flags & 1 > 0;
                if !mine {
                    self.meet(if who.is_empty() { chat } else { who });
                }
                let (id, old, kind, link) = std::mem::take(&mut self.next);
                let text = match text.char_indices().nth(LONG) {
                    Some((end, _)) => format!("{}{CUT}", &text[..end]),
                    None => text.into(),
                };
                let line = Entry {
                    id: if old.is_empty() { id } else { old.clone() },
                    edited: flags & 16 > 0,
                    named: flags & 64 > 0,
                    pinned: flags & 128 > 0,
                    kind,
                    link,
                    time: time.into(),
                    who: if who.is_empty() { chat } else { who }.into(),
                    text,
                    warn: match flags & 6 {
                        _ if flags & 32 > 0 && !self.chats.iter().any(|c| c.public && c.name == chat) => "not encrypted",
                        6 => "unverified, not post-quantum",
                        4 => "not post-quantum",
                        2 => "unverified",
                        _ => "",
                    },
                    number: number.parse().unwrap_or(0),
                    letter: letter.parse().unwrap_or(0),
                    mine,
                    ..Default::default()
                };
                if let Some(c) = self.asking.iter_mut().find(|c| c.name == chat) {
                    match c.lines.iter_mut().find(|l| !old.is_empty() && l.id == old) {
                        Some(l) => *l = line,
                        None => c.lines.push(line),
                    }
                    let extra = c.lines.len().saturating_sub(ASKED);
                    c.lines.drain(..extra);
                    return;
                }
                let at = self.open(chat, !who.is_empty());
                let lines = self.chats[at].lines.iter_mut().rev();
                if let Some(l) = { lines }.find(|l| !old.is_empty() && l.id == old && l.mine == mine && l.who == line.who) {
                    (l.text, l.warn, l.edited, l.number, l.state) = (line.text, line.warn, true, line.number, String::new());
                    (l.kind, l.link, l.art, l.fine) = (line.kind, line.link, None, None);
                    return;
                }
                match self.letter(at, line.letter) {
                    Some(old) => {
                        let time = line.time.rsplit(' ').next().unwrap_or("").to_string();
                        *old = Entry { time, day: std::mem::take(&mut old.day), fresh: old.fresh, ..line };
                    }
                    None => self.add(at, line, flags & 8 > 0),
                }
            }
            ["q", time, chat, letter, text] => {
                let at = self.open(chat, false);
                let letter = letter.parse().unwrap_or(0);
                if self.letter(at, letter).is_none() {
                    self.add(at, Entry {
                        time: time.into(),
                        text: text.into(),
                        state: "waiting".into(),
                        letter,
                        mine: true,
                        ..Default::default()
                    }, false);
                }
            }
            ["=", chat, letter] => {
                let at = self.open(chat, false);
                if let Some(old) = self.letter(at, letter.parse().unwrap_or(0)) {
                    old.state = WAITS.into();
                }
            }
            ["x", chat, letter] => {
                let at = self.open(chat, false);
                if let Some(old) = self.letter(at, letter.parse().unwrap_or(0)) {
                    old.state = "not sent".into();
                }
            }
            ["s", chat, number, state] => {
                let number = number.parse().unwrap_or(0);
                for c in self.chats.iter_mut().chain(&mut self.closed).filter(|c| c.name == chat) {
                    for l in c.lines.iter_mut().filter(|l| l.mine && l.number == number) {
                        l.state = state.into();
                    }
                }
            }
            ["n", time, chat, text] => {
                let bare = |s: &&str| s.len() >= 64 && s.bytes().all(|c| c.is_ascii_hexdigit());
                let print = text.rsplit_once(": ").map(|s| s.1).filter(bare).map_or(0, |s| s.len() + 2);
                let short = if print > 0 { format!("{}, /verify shows it", &text[..text.len() - print]) } else { text.into() };
                let text = short.as_str();
                let at = self.chats.iter().position(|c| c.name == chat);
                let far = at.is_none() && !chat.is_empty();
                let long = if chat.is_empty() { text.into() } else { format!("{chat}: {text}") };
                if at.unwrap_or(0) != self.at || self.page.is_some() {
                    self.status = long.clone();
                }
                let text = if far { long } else { text.into() };
                let line = Entry { time: time.into(), text, note: true, ..Default::default() };
                self.forget(at.unwrap_or(0), &line);
                self.add(at.unwrap_or(0), line, false);
            }
            _ => {
                self.status = s.replace('\t', " ");
                self.add(0, Entry { text: self.status.clone(), note: true, ..Default::default() }, false);
            }
        }
    }

    fn forget(&mut self, at: usize, new: &Entry) {
        let c = &mut self.chats[at];
        let last = c.lines.iter().rposition(|l| !l.note).map_or(0, |i| i + 1);
        if new.news() {
            return;
        }
        if let Some(i) = c.lines[last..].iter().rposition(|l| l.text == new.text) {
            c.lines[last + i].stale = true;
            self.prune(|_, l| l.stale);
        }
    }

    fn waits(&mut self, who: &str) {
        let state = if self.known.contains(who) { "waiting" } else { WAITS };
        for c in self.chats.iter_mut().chain(&mut self.closed).filter(|c| c.name == who && !c.group) {
            c.lines.iter_mut().filter(|l| l.waiting()).for_each(|l| l.state = state.into());
        }
    }

    fn unsend(&mut self) {
        let c = &mut self.chats[self.at];
        let hit = |l: &Entry| l.mine && (!l.fixed() || l.waiting());
        c.pick = match c.pick {
            Some(p) => c.lines.get(p).is_some_and(hit).then_some(p),
            None => c.lines.iter().rposition(hit),
        };
        let Some((text, early)) = self.picked().map(|l| (l.text.replace('\x0b', " "), l.waiting())) else {
            self.status = if self.chats[self.at].public { "what is sent to a public group can't be taken back" } else { "only your own messages" }.into();
            return;
        };
        if early {
            let list = vec![item("keep it", "", "keep"), item("don't send it", "", "drop")];
            let about = "it was not sent yet, so nobody saw it".into();
            self.sheet = Some(Sheet { title: "take this message back?".into(), ask: text, about, at: 0, list });
            return;
        }
        let list = vec![item("keep it", "", "keep"), item("delete it", "", "unsend")];
        let about = "here, and their app is asked to delete it too".into();
        self.sheet = Some(Sheet { title: "delete this message?".into(), ask: text, about, at: 0, list });
    }

    fn wanted(&self, hit: impl Fn(&&Entry) -> bool) -> Option<&Entry> {
        match self.chats[self.at].pick {
            Some(_) => self.picked().filter(hit),
            None => self.chats[self.at].lines.iter().rev().find(hit),
        }
    }

    fn offer(&mut self, link: Option<u64>) {
        let file = |l: &&Entry| l.link > 0 && link.is_none_or(|n| l.link == n);
        let found = match link {
            Some(_) => self.chats[self.at].lines.iter().rev().find(file),
            None => self.wanted(file),
        };
        let Some(l) = found else {
            self.status = "there is no file to open here".into();
            return;
        };
        let name = l.text.strip_prefix("file ").unwrap_or(&l.text);
        let how = self.kinds.iter().find(|k| k[0] == l.kind).map_or("", |k| &k[2]);
        let mut list = vec![item("open it", "", format!("view {}", l.link)), item("save it", "", format!("save {}", l.link)), item("not now", "", "keep")];
        let ask = match l.kind == "other" {
            true => format!("do you want to save {name}?"),
            false => format!("do you want to open {name}?"),
        };
        if l.kind == "other" {
            list.remove(0);
        }
        let at = if l.kind == "document" { 2 } else { 0 };
        let about = format!("{how}\nit is saved in ~/Downloads");
        self.sheet = Some(Sheet { title: if l.kind == "other" { "a file".into() } else { format!("a {} file", l.kind) }, ask, about, at, list });
    }

    fn show(&mut self, kind: &str, link: u64, path: &str) {
        let mut raw = Vec::new();
        let most = if kind == "picture" { 64 << 20 } else { 1 << 18 };
        let read = File::open(path).and_then(|f| f.take(most).read_to_end(&mut raw));
        let name = path.rsplit('/').next().unwrap_or(path).to_string();
        let mut view = View { name, text: String::new(), image: None, at: 0, high: 1 };
        if kind == "picture" {
            view.image = picture::whole(&raw, 8000).map(|p| picture::fit(&p, picture::BIG, picture::BIG));
            let Some(image) = &view.image else {
                self.say("that picture can't be shown, it is saved in ~/Downloads");
                return;
            };
            let art = picture::fit(image, 36, 20);
            let fine = self.way.map(|_| picture::fit(image, 36 * self.cell.0 as u32, 10 * self.cell.1 as u32));
            for l in self.chats.iter_mut().flat_map(|c| &mut c.lines).filter(|l| l.link == link) {
                (l.art, l.fine) = (Some(art.clone()), fine.clone());
            }
        } else {
            if read.is_err() {
                self.say("could not read that file");
                return;
            }
            let text = String::from_utf8_lossy(&raw).replace("\r\n", "\n").replace('\t', "    ");
            view.text = text.chars().filter(|c| *c == '\n' || !blank(*c)).map(|c| if c == '\n' { '\x0b' } else { c }).collect();
            if raw.len() as u64 == most {
                view.text += "\x0b\x0bthis is only the beginning, the whole file is in ~/Downloads";
            }
        }
        (self.sheet, self.view) = (None, Some(view));
    }

    fn leaf(&mut self, code: KeyCode) {
        let Some(v) = &mut self.view else { return };
        v.at = match code {
            KeyCode::Up | KeyCode::Char('k') => v.at.saturating_sub(1),
            KeyCode::Down | KeyCode::Char('j') => v.at + 1,
            KeyCode::PageUp => v.at.saturating_sub(v.high),
            KeyCode::PageDown | KeyCode::Char(' ') => v.at + v.high,
            KeyCode::Home | KeyCode::Char('g') => 0,
            KeyCode::End | KeyCode::Char('G') => usize::MAX / 2,
            KeyCode::Esc | KeyCode::Enter | KeyCode::Char('q') => return self.view = None,
            _ => v.at,
        };
    }

    fn react(&mut self, face: &str) {
        let Some((id, old)) = self.wanted(|l| !l.note && !l.fixed() && (l.mine || l.state.is_empty())).map(|l| {
            (l.id.clone(), l.reacts.iter().find(|r| r.0.is_empty()).map(|r| r.1.clone()).unwrap_or_default())
        }) else {
            self.status = "there is no message to react to here".into();
            return;
        };
        if face.is_empty() {
            let mut list: Vec<Item> = FACES.iter().map(|f| item(f.0, f.1, format!("/react {}", f.0))).collect();
            if !old.is_empty() {
                list.push(item("take it back", old.clone(), format!("/react {old}")));
            }
            self.sheet = Some(Sheet { title: "react".into(), list, ..Default::default() });
            return;
        }
        let name = face.trim_matches(':').to_lowercase();
        let face = EMOJI.iter().find(|e| e.0 == name).map_or(face, |e| e.1);
        if face.is_ascii() || face.len() > 32 || face.contains(char::is_whitespace) {
            self.status = "use: /react, or /react heart".into();
            return;
        }
        let s = format!("/react {} {id} {}", self.chats[self.at].name, if face == old { "" } else { face });
        self.tell(&s);
        self.close();
    }

    fn split(&mut self) {
        if self.beside.take().is_some() {
            return;
        }
        let count = self.chats.len();
        let next = (1..count).find(|i| *i != self.at).unwrap_or(0);
        let other = if self.before > 0 && self.before != self.at && self.before < count { self.before } else { next };
        match count {
            1 => self.status = "that needs a second chat".into(),
            _ => (self.beside, self.flip) = (Some(other), false),
        }
    }

    fn binds(&self) -> Vec<(String, String)> {
        let all = self.option("binds").split('|').filter_map(|b| b.split_once(' '));
        all.map(|(a, b)| (a.into(), b.into())).collect()
    }

    fn bind(&mut self, rest: &str) {
        let mut all = self.binds();
        let (key, to) = rest.split_once(' ').map_or((rest, ""), |(a, b)| (a, b.trim()));
        if key.is_empty() {
            let mut list: Vec<Item> = all.into_iter().map(|(a, b)| item(a.clone(), b, format!("/bind {a} "))).collect();
            list.push(item("a new one", "like: f5 /mute, or ctrl+j ctrl+n, or ctrl+t none", "/bind "));
            self.sheet = Some(Sheet { title: "your own keys".into(), list, ..Default::default() });
            return;
        }
        let known = unspell(key).map(|k| spell(k.0, k.1));
        let Some(key) = known else {
            self.say("no such key. they look like f5, ctrl+g, alt+x, pageup, or one letter for the vim keys");
            return;
        };
        let word = to.split(' ').next().unwrap_or("");
        if !to.is_empty() && to != "none" && unspell(to).is_none() && !COMMANDS.iter().any(|c| c.0 == word) || to.contains('|') {
            self.say("a key can do a command like /mute, act as another key, or do nothing: none");
            return;
        }
        let easy = !key.starts_with("ctrl+") && !key.starts_with("alt+") && !matches!(unspell(&key), Some((KeyCode::F(_), _)));
        if easy && matches!(word, "/answer" | "/yes" | "ctrl+y") {
            self.say("answering needs ctrl, alt or an f key, so nobody answers by accident");
            return;
        }
        all.retain(|b| b.0 != key);
        if !to.is_empty() {
            all.push((key.clone(), to.into()));
        }
        let all: Vec<String> = all.into_iter().map(|(a, b)| format!("{a} {b}")).collect();
        self.change("binds", &all.join("|"));
        self.say(&if to.is_empty() { format!("{key} is back to normal") } else { format!("{key} is now {to}") });
    }

    fn switch(&mut self, name: &str) {
        if !name.is_empty() {
            return self.part(&format!("quit /account {}", name.to_lowercase()));
        }
        let mut list: Vec<Item> = self.accounts.iter().map(|a| item(a.0.clone(), if a.1 { "in use now" } else { "" }, format!("/account {}", a.0))).collect();
        list.push(item("another one", "type a name for it, only you see it", "/account "));
        self.sheet = Some(Sheet { title: "accounts".into(), list, ..Default::default() });
    }

    fn start_edit(&mut self) {
        let c = &self.chats[self.at];
        let hit = |l: &&Entry| l.mine && l.link == 0 && !l.fixed();
        let found = match c.pick {
            Some(p) => c.lines.get(p).filter(hit),
            None => c.lines.iter().rev().find(hit),
        };
        let Some((id, text)) = found.map(|l| (l.id.clone(), l.text.replace('\x0b', "\n"))) else {
            self.status = if c.public { "what is sent to a public group can't be changed" } else { "only your own messages, once they are sent" }.into();
            return;
        };
        self.stop_edit();
        let old = std::mem::replace(&mut self.input, text.chars().collect());
        self.edit = Some((id, old));
        self.cursor = self.input.len();
        self.type_again();
    }

    fn stop_edit(&mut self) -> Option<String> {
        let (id, old) = self.edit.take()?;
        self.input = old;
        self.cursor = self.input.len();
        Some(id)
    }

    fn submit(&mut self) {
        let line: String = self.input.drain(..).collect::<String>().trim().into();
        self.cursor = 0;
        if let Some(id) = self.stop_edit() {
            if !line.is_empty() {
                let s = format!("/edit {} \x01{id}\x0b{}", self.chats[self.at].name, line.replace('\n', "\x0b"));
                self.tell(&s);
            }
            return;
        }
        if line.is_empty() {
            return;
        }
        if self.past.last() != Some(&line) {
            self.past.push(line.clone());
        }
        self.back = self.past.len();
        if !line.starts_with('/') || line.starts_with("/me ") {
            if self.at > 0 {
                let chat = &self.chats[self.at];
                let answer = self.answer.take().filter(|(name, quote, _)| !chat.group && *name == chat.name && line.starts_with(quote.as_str()));
                let s = match answer {
                    Some((name, _, id)) => format!("/reply {name} {id}\x0b{}", line.replace('\n', "\x0b")),
                    None => format!("{} {}", chat.name, line.replace('\n', "\x0b")),
                };
                self.tell(&s);
            } else if (address(&line) || invite(&line).is_some()) && !line.contains(char::is_whitespace) {
                self.run(&format!("/open {line}"));
            } else {
                self.say("nobody gets this, it is not a chat. choose one on the list, or type the address of a friend, like name@server");
            }
            return;
        }
        self.run(&line.replace('\n', " "));
    }

    fn run(&mut self, line: &str) {
        let (cmd, rest) = line.split_once(' ').unwrap_or((line, ""));
        let rest = rest.trim();
        let first = rest.split(' ').next().unwrap_or("");
        let Some(&(_, needs, _)) = COMMANDS.iter().find(|c| c.0 == cmd) else {
            let hint = meant(cmd).map_or("/help shows them all".into(), |m| format!("did you mean {m}?"));
            return self.say(&format!("no such command, {hint}"));
        };
        match cmd {
            "/quit" => self.part("quit"),
            "/find" => self.hunt(rest),
            "/close" if self.at > 0 && !self.chats[self.at].group => {
                let c = self.shut(self.at);
                self.tell(&format!("/close {}", c.name));
                self.status = format!("closed, /open {} brings it back", c.name);
                self.closed.push(c);
            }
            "/close" => self.say("open a chat with one person first, a group has /leave"),
            "/plain" if rest.is_empty() => match self.at > 0 && !self.chats[self.at].group {
                true if self.bare.get(&self.chats[self.at].name) == Some(&'2') => self.say("this chat is not encrypted already, /plain off stops that"),
                true => {
                    let name = self.chats[self.at].name.clone();
                    let ask = format!("write to {} without encryption?", self.name(&name));
                    let about = match self.bare.get(&name) {
                        Some('3') => "they had encryption before and now their keys are gone. maybe\nthey changed their app, maybe a server hides the keys to read\nalong. ask them some other way first",
                        Some('1') => "your server, theirs and whoever runs them can read and keep\nwhat you both write. if their app can encrypt, clove still does",
                        _ => "their app can encrypt, this turns it off for what you write.\nyour server, theirs and whoever runs them can read and keep it.\n/plain off turns it on again",
                    }.into();
                    let list = vec![item("not now", "", "keep"), item("write anyway", "", format!("plain {name} yes"))];
                    self.sheet = Some(Sheet { title: "no encryption".into(), ask, about, at: 0, list });
                }
                false => self.say("open a chat with one person first, then /plain"),
            },
            "/older" if rest.is_empty() => match self.at > 0 && self.bare.get(&self.chats[self.at].name) == Some(&'4') {
                true => {
                    let name = self.chats[self.at].name.clone();
                    let ask = format!("use the older omemo with {}?", self.name(&name));
                    let about = "it is still encrypted, but not safe from quantum computers.\nmaybe they changed their app, maybe a server hides the new keys.\nask them some other way first".into();
                    let list = vec![item("not now", "", "keep"), item("use older", "", format!("older {name}"))];
                    self.sheet = Some(Sheet { title: "older encryption".into(), ask, about, at: 0, list });
                }
                false => self.say("clove uses the best encryption their app has already"),
            },
            "/address" if rest == "only" => self.tell(&format!("/copy {}", self.me)),
            "/address" if rest == "keys" => self.tell("/link"),
            "/address" => {
                let about = "with keys, for clove, monocles, conversations and monal:\nwhoever opens it has you verified from the start\n\nwithout, for gajim, dino, websites and everything else:\nthey compare your words or fingerprint later".into();
                let list = vec![item("address and keys", "", "/address keys"), item("only the address", "", "/address only")];
                self.sheet = Some(Sheet { title: "copy your address".into(), ask: "which app does your friend use?".into(), about, at: 0, list });
            }
            "/help" => {
                let (keys, vim) = KEYS.split_at(KEYS.iter().position(|k| k.0 == "esc").unwrap_or(0));
                let show = |k: &(&'static str, &'static str)| item(k.0, k.1, "");
                let all = COMMANDS.iter().filter(|c| c.0 != "/help").map(|c| item(c.0, c.2, format!("{} ", c.0)));
                let mut list: Vec<Item> = keys.iter().map(show).chain(all).chain(vim.iter().map(show)).collect();
                let word = rest.to_lowercase();
                list.retain(|i| i.0.contains(&word) || i.1.contains(&word));
                if list.is_empty() {
                    return self.say("nothing about that, /help alone shows everything");
                }
                self.sheet = Some(Sheet { title: "help".into(), at: 0, list, ..Default::default() });
            }
            "/keys" | "/verify" if rest.is_empty() && self.chats[self.at].public => self.say("nobody can be verified in a public group"),
            "/keys" | "/verify" if rest.is_empty() || (rest == first && address(first)) => {
                let who = match (rest.is_empty(), self.at) {
                    (false, _) => first.to_lowercase(),
                    (_, 0) => self.me.clone(),
                    _ => self.chats[self.at].name.clone(),
                };
                self.tell(&format!("/keys {who}"));
                self.keys = Some(Keys { who, list: Vec::new(), at: 0, ask: None, letters: false });
            }
            "/name" if self.at > 0 => {
                let who = self.chats[self.at].name.clone();
                let name: String = rest.chars().take(64).collect();
                self.tell(&format!("/name {who} {name}"));
                match name.is_empty() {
                    true => self.names.remove(&who),
                    false => self.names.insert(who, name),
                };
            }
            "/menu" => self.sheet = Some(self.actions()),
            "/call" if rest.is_empty() => match self.at > 0 && !self.chats[self.at].group {
                true => {
                    let title = format!("call {}", self.name(&self.chats[self.at].name));
                    self.sheet = Some(match self.call {
                        Some(_) => Sheet { title, list: self.ways(), ..Default::default() },
                        None => {
                            let relay = if self.relays() { "a relay hides it from them, your server sees it\n" } else { "" };
                            let about = format!("over i2p hides your ip address, with more delay\n{relay}directly has less delay, but calls will reveal ip");
                            let mut list = vec![item("over i2p", "", "/call i2p"), item("directly", "", "/call direct")];
                            if self.relays() {
                                list.insert(1, item("over a relay", "", "/call relay"));
                            }
                            Sheet { title, ask: "how do you want to call?".into(), about, at: 0, list }
                        }
                    });
                }
                false => self.say("open a chat with one person first, then /call"),
            },
            "/edit" => self.start_edit(),
            "/unsend" => self.unsend(),
            "/lock" => self.locked = true,
            "/second" => (self.locked, self.second) = (true, true),
            "/screen" if self.share.is_empty() && self.call.as_ref().is_some_and(|c| c.what == "talking") => (self.locked, self.filming) = (true, true),
            "/screen" => self.tell("/screen"),
            "/view" => self.offer(None),
            "/get" if rest.is_empty() => match self.wanted(|l| l.link > 0).map(|l| l.link) {
                Some(n) => self.tell(&format!("/get {n}")),
                None => self.status = "there is no file to save here".into(),
            },
            "/files" => {
                let mut list = Vec::new();
                for [name, ends, how] in &self.kinds {
                    list.push(item(name.clone(), if ends.is_empty() { "everything else".into() } else { ends.clone() }, ""));
                    list.push(item("", how.clone(), ""));
                }
                self.sheet = Some(Sheet { title: "what happens when you open a file".into(), list, ..Default::default() });
            }
            "/requests" => self.requests(rest),
            "/accept" if address(first) => {
                let who = first.to_lowercase();
                self.tell(&format!("/accept {who}"));
                if let Some(at) = self.admit(&who) {
                    self.go(at);
                }
            }
            "/accept" => self.requests(""),
            "/react" => self.react(rest),
            "/split" => self.split(),
            "/bind" => self.bind(rest),
            "/account" => self.switch(rest),
            "/clear" if self.at > 0 => {
                let c = &mut self.chats[self.at];
                c.lines.clear();
                self.hold = None;
                (c.mark, c.pick, c.scroll) = (None, None, 0);
                let s = format!("/clear {}", c.name);
                self.tell(&s);
            }
            "/clear" => self.say("open a chat first"),
            "/block" if rest.is_empty() && (self.at == 0 || self.chats[self.at].group) => self.say("use: /block name@server"),
            "/mute" if rest == "names" && !self.chats[self.at].group => self.say("that only works in a group"),
            "/mute" if self.at > 0 => {
                let c = &mut self.chats[self.at];
                c.names = rest == "names";
                c.muted = c.names || !c.muted;
                let (muted, names, name) = (c.muted, c.names, c.name.clone());
                self.tell(&format!("{} {name}{}", if muted { "/mute" } else { "/unmute" }, if names { " 2" } else { "" }));
                self.say(match muted {
                    _ if names => "muted, except when somebody writes your name or answers you",
                    true => "muted, calls still ring",
                    false => "not muted anymore",
                });
            }
            "/pin" if self.at > 0 => {
                let n = self.chats.iter().chain(&self.closed).map(|c| c.pin).max().unwrap_or(0) + 1;
                let c = &mut self.chats[self.at];
                c.pin = if c.pin > 0 { 0 } else { n };
                let s = if c.pin > 0 { format!("/pin {} {n}", c.name) } else { format!("/unpin {}", c.name) };
                self.status = if c.pin > 0 { "pinned, this chat stays at the top" } else { "not pinned anymore" }.into();
                self.tell(&s);
                self.settle();
            }
            "/pin" | "/pins" if self.at == 0 => self.say("open a chat first"),
            "/pins" => self.pins(),
            "/forward" => self.forward(rest),
            "/record" if rest == "off" || (rest.is_empty() && self.record.is_some()) => self.tell(line.trim_end()),
            "/record" if self.at > 0 => self.tell(&format!("/record {}", self.chats[self.at].name)),
            "/record" => self.say("open a chat first, then /record"),
            "/mute" => self.say("open a chat first"),
            "/name" => self.say("open a chat first, then /name bob"),
            "/theme" => match THEMES.iter().position(|t| t.name == rest) {
                Some(at) => {
                    self.change("theme", THEMES[at].name);
                }
                None => {
                    let list = THEMES.iter().map(|t| item(t.name, t.about, format!("/theme {}", t.name))).collect();
                    self.sheet = Some(Sheet { title: "themes".into(), at: self.theme, list, ..Default::default() });
                }
            },
            "/settings" => {
                self.stop_edit();
                self.page = Some(Page { at: 0, typing: None, choice: None });
                let me = self.me.clone();
                self.look(&me);
                self.sounds.clear();
                self.tell("/sounds");
            }
            "/nick" => {
                let name: String = rest.chars().filter(|c| !c.is_control()).take(64).collect();
                self.change("nick", &name);
            }
            "/seen" if matches!(rest, "on" | "off") => {
                self.change("seen", rest);
                self.say(if rest == "on" { "people see when you read" } else { "nobody sees when you read" });
            }
            "/seen" => self.say("use: /seen on, or /seen off"),
            "/picture" if rest == "off" => {
                self.portray(&self.me.clone(), None);
                self.looked.remove(&self.me);
                self.tell("/picture off");
            }
            "/picture" => {
                let mut raw = Vec::new();
                let _ = File::open(real(rest)).and_then(|f| f.take(HUGE).read_to_end(&mut raw));
                let png = picture::load(&raw, 12000, picture::SENT).and_then(|p| picture::png(&p));
                match (png, &self.pixels) {
                    (Some(png), Some(out)) if out.write_all_at(&png, 0).is_ok() => {
                        self.tell(&format!("/picture {}", png.len()));
                        self.portray(&self.me.clone(), picture::load(&png, 2048, picture::SHOWN));
                        self.looked.remove(&self.me);
                        self.say("sending your picture. it is not encrypted: your server and anyone who knows your address can see it");
                    }
                    _ => self.say("use: /picture file, with a png, jpeg or webp picture"),
                }
            }
            "/open" if invite(first).is_some() => {
                let Some((who, keys, group)) = invite(first) else { return };
                if group {
                    return self.say(&format!("that is a group: /join {who}"));
                }
                if who != self.me {
                    self.run(&format!("/open {who}"));
                }
                if !keys.is_empty() {
                    let ask = format!("did {} give you this link directly?", if who == self.me { "your other device" } else { &who });
                    let about = "in person, or over another app you trust. then clove trusts the\nkeys in it. a server that carried it could have put in its own".into();
                    let list = vec![item("yes, trust them", "", format!("pair {who} {keys}")), item("not sure", "", "keep")];
                    self.sheet = Some(Sheet { title: "keys in the link".into(), ask, about, at: 1, list });
                }
            }
            "/open" if address(first) => {
                let at = self.open(&first.to_lowercase(), false);
                self.go(at);
                if self.chats[at].lines.is_empty() && !self.known.contains(&self.chats[at].name) {
                    self.say(match self.option("people") {
                        "write right away" => "write right away if you like. /verify makes sure that it is really them",
                        _ => "write already if you like, it goes out once you made sure it is really them: /verify shows their devices, compare one and trust it",
                    });
                }
            }
            "/contacts" if self.listed.is_empty() => self.say("nobody is in the contact list on your server"),
            "/contacts" => {
                let about = |ok: bool| if ok { "" } else { "didn't accept you yet" };
                let list = self.listed.iter().map(|(who, ok)| item(who.clone(), about(*ok), format!("/open {who}"))).collect();
                self.sheet = Some(Sheet { title: "contacts on your server".into(), list, ..Default::default() });
            }
            "/open" => self.say("use: /open name@server, or a link that starts with xmpp:"),
            _ => {
                let given = rest.split(' ').filter(|w| !w.is_empty()).count();
                let here = needs > 0 && self.at > 0 && (given < needs || !address(first));
                let full = match here {
                    true => format!("{cmd} {} {rest}", self.chats[self.at].name),
                    false => format!("{cmd} {rest}"),
                };
                self.tell(full.trim_end());
                if matches!(cmd, "/join" | "/create" | "/public") && address(first) {
                    let at = self.open(&first.to_lowercase(), true);
                    self.go(at);
                }
                if cmd == "/leave" {
                    let name = if here { self.chats[self.at].name.clone() } else { first.to_lowercase() };
                    if let Some(at) = self.chats.iter().skip(1).position(|c| c.name == name && c.group) {
                        if self.shut(at + 1).pin > 0 {
                            self.tell(&format!("/unpin {name}"));
                        }
                        self.tell(&format!("/clear {name}"));
                    }
                }
            }
        }
    }

    pub fn streaming(&self) -> bool {
        matches!(self.share.as_str(), "showing" | "looking") && self.call.as_ref().is_some_and(|c| c.what == "talking")
    }

    fn ways(&self) -> Vec<Item> {
        match &self.call {
            Some(c) if c.what == "ringing" => vec![item("accept", "ctrl+y", "/answer"), item("decline", "ctrl+x", "/hangup")],
            Some(c) => {
                let mut list = vec![
                    item(if c.mic { "microphone off" } else { "microphone on" }, "ctrl+t", "/mic"),
                    match self.share.as_str() {
                        "" => item("show your screen", "asks what they should see", "/screen"),
                        "offered" => item("look at their screen", "opens in mpv", "/watch"),
                        "looking" | "opening" => item("close their screen", "", "/watch"),
                        _ => item("stop showing your screen", "", "/screen"),
                    },
                ];
                if c.what == "talking" {
                    list.insert(1, item(if c.voice { "mute their voice" } else { "hear their voice" }, "only for you, they aren't told", "/voice"));
                }
                if self.streaming() {
                    let s = &self.stream;
                    list.extend(QUALITY.iter().enumerate().filter(|(i, _)| *i != s.kind).map(|(_, q)| item(format!("{} picture", q.0), q.1, format!("/stream {}", q.0))));
                    if s.sound > 0 {
                        list.push(item(if s.sound == 1 { "sound of the screen off" } else { "sound of the screen on" }, "", "/stream mute"));
                    }
                    if s.sound > 0 && self.share == "looking" {
                        list.push(item("louder", format!("{}% now", s.loud), "/stream louder"));
                        list.push(item("quieter", "", "/stream quieter"));
                    }
                }
                list.push(item("hang up", "ctrl+x", "/hangup"));
                list
            }
            None => {
                let mut list = vec![item("call over i2p", "hides your ip address, more delay", "/call i2p")];
                if self.relays() {
                    list.push(item("call over a relay", "hides it from them, your server sees it", "/call relay"));
                }
                list.push(item("call directly", "least delay, but calls will reveal ip", "/call direct"));
                list
            }
        }
    }

    fn relays(&self) -> bool {
        !self.me.ends_with(".i2p") && self.option("tor") != "on"
    }

    fn actions(&self) -> Sheet {
        let c = &self.chats[self.at];
        let mut list = Vec::new();
        let mut add = |name: &'static str, about: &'static str, line: &str| list.push(item(name, about, line));
        if self.at == 0 {
            add("start a chat", "with name@server", "/open ");
            if !self.listed.is_empty() {
                add("contacts", "the list on your server", "/contacts");
            }
            add("join a group", "its name, or group@server", "/join ");
            add("make a group", "with a name, like hikers", "/create ");
            if !self.asking.is_empty() {
                add("message requests", "strangers who wrote to you", "/requests");
            }
            add("search", "words in all your chats", "/find ");
            add("your devices", "to compare with others", "/verify");
            add("copy your address", "to give it to people", "/address");
            add("status", "online, away or busy", "/status ");
            add("settings", "name, picture, colours, sound", "/settings");
            add("accounts", "use another one, or make one", "/account");
            add("your own keys", "change what a key does", "/bind");
            add("files", "what happens with each kind", "/files");
            add("backup", "an encrypted copy of your account", "/backup");
            add("lock", "your passphrase opens it again", "/lock");
            add("help", "every command and key", "/help");
            add("delete your account", "asks for your passphrase first", "/delete");
            return Sheet { title: "menu".into(), at: 0, list, ..Default::default() };
        }
        if c.group {
            add("members", "who is here", "/members");
            add("invite", "with name@server", "/invite ");
        }
        if !c.public {
            add("devices", "compare and verify them", "/verify");
            add("send a file", "tab completes the path", "/send ");
            add("voice message", "ctrl+r, again sends it", "/record");
        }
        add("side by side", "with another chat, alt+s", "/split");
        if !c.public {
            add("disappearing messages", "like 1 day, or off", "/timer ");
        }
        add(if c.pin > 0 { "unpin" } else { "pin" }, "at the top of your list", "/pin");
        if c.lines.iter().any(|l| l.pinned) {
            add("pinned messages", "", "/pins");
        }
        add(if c.muted { "unmute" } else { "mute" }, "no notifications from here", "/mute");
        if c.group && !c.names {
            add("only my name", "muted, until somebody writes it", "/mute names");
        }
        if c.group {
            add("leave", "enter again to do it", "/leave ");
        } else {
            match self.bare.get(&c.name) {
                Some('2') => add("encrypt again", "what you write from now on", "/plain off"),
                _ => add("stop encrypting", "it says who can read it first", "/plain"),
            }
            add("profile", "what they made public", "/profile");
            add("rename", "only you see it", "/name ");
            match self.blocked.contains(&c.name) {
                true => add("unblock", "", "/unblock"),
                false => add("block", "no messages or calls", "/block"),
            }
            add("close", "off your list, until one of you writes", "/close");
        }
        add("clear", "only here, enter again to do it", "/clear ");
        if !c.group {
            list.splice(0..0, self.ways());
        }
        Sheet { title: self.name(&c.name).into(), at: 0, list, ..Default::default() }
    }

    fn message(&mut self) {
        let Some(l) = self.picked().filter(|l| !l.note) else { return };
        let mut list = Vec::new();
        if l.link > 0 {
            list.push(item("open", "asks first, says how", "/view"));
            list.push(item("save", "in ~/Downloads", format!("save {}", l.link)));
        }
        list.push(item("reply", "quotes it", "reply"));
        if !l.fixed() {
            list.push(item("react", "with an emoji", "/react"));
        }
        if !l.waiting() && l.state != "not sent" {
            list.push(item("forward", "to another chat", "/forward"));
        }
        if !l.waiting() && !l.id.is_empty() {
            list.push(item(if l.pinned { "unpin" } else { "pin" }, "at the top of this chat, only you see it", "mark"));
        }
        if l.link == 0 {
            list.push(item("copy", "the whole text", "copy"));
        }
        if l.mine && l.link == 0 && !l.fixed() {
            list.push(item("edit", "they see that you changed it", "/edit"));
        }
        if l.mine && l.waiting() {
            list.push(item("don't send it", "it was not sent yet", "/unsend"));
        } else if l.mine && !l.fixed() {
            list.push(item("delete", "for them too", "/unsend"));
        }
        if !draw::links(&l.text).is_empty() {
            list.push(item("open link", "in your browser", "link"));
        }
        self.sheet = Some(Sheet { title: "message".into(), at: 0, list, ..Default::default() });
    }

    fn copy(&mut self) {
        if let Some(s) = self.picked().map(|l| format!("/copy {}", l.text)) {
            self.tell(&s);
        }
    }

    pub fn held(&self) -> Option<((usize, usize, usize), (usize, usize, usize))> {
        let [a, b] = self.hold.filter(|h| h[0] != h[1])?;
        Some((a.min(b), a.max(b)))
    }

    fn drag(&mut self, x: u16, y: u16, done: bool) {
        let (to, area) = (draw::place(self, x, y), self.seen.0);
        if let (Some(h), Some(to)) = (&mut self.hold, to) {
            h[1] = to;
        }
        if !done {
            return self.scroll((y < area.y) as isize - (y >= area.bottom()) as isize);
        }
        let text = draw::taken(self);
        if !text.is_empty() {
            self.tell(&format!("/copy {text}"));
        } else if let Some(url) = self.links.iter().find(|l| l.0.contains((x, y).into())).map(|l| l.1.clone()) {
            self.visit(&url);
        }
        self.hold = None;
    }

    fn follow(&mut self) {
        if self.picked().is_some_and(|l| l.link > 0) {
            return self.offer(None);
        }
        match self.picked().and_then(|l| Some(l.text[draw::links(&l.text).first()?.clone()].to_string())) {
            Some(url) => self.visit(&url),
            None => self.status = "choose a message with a link first, using j and k".into(),
        }
    }

    fn close(&mut self) {
        self.sheet = None;
        self.theme = self.saved();
        if self.mode == Mode::Insert {
            self.chats[self.at].pick = None;
        }
    }

    fn saved(&self) -> usize {
        THEMES.iter().position(|t| t.name == self.option("theme")).unwrap_or(0)
    }

    pub fn hidden(&self) -> bool {
        !self.focus && self.option("hide") == "on"
    }

    pub fn title(&self) -> String {
        let new: usize = self.chats.iter().filter(|c| !c.muted || (c.names && c.called > 0)).map(|c| c.unread).sum();
        match &self.call {
            _ if self.hidden() => "clove".into(),
            Some(_) if self.ringing() => "clove, incoming call".into(),
            Some(_) => "clove, in a call".into(),
            None if new > 0 => format!("clove ({new})"),
            None => "clove".into(),
        }
    }

    fn act(&mut self, line: &str) {
        match line {
            "" => return,
            "reply" => self.reply(),
            "copy" => self.copy(),
            "link" => self.follow(),
            "mark" => self.pinned(),
            "quit" => self.quit = true,
            "drop" => {
                if let Some(letter) = self.picked().filter(|l| l.waiting()).map(|l| l.letter) {
                    let name = self.chats[self.at].name.clone();
                    self.tell(&format!("/drop {name} {letter}"));
                    self.prune(|c, l| c == name && l.letter == letter && l.waiting());
                }
            }
            "unsend" => {
                if let Some(s) = self.picked().map(|l| format!("/unsend {} {}", self.chats[self.at].name, l.id)) {
                    self.tell(&s);
                    self.status = "it goes away here once they were asked to delete it".into();
                }
            }
            _ => {
                if let Some(s) = line.strip_prefix("pair ") {
                    self.tell(&format!("/pair {s}"));
                } else if let Some(s) = line.strip_prefix("plain ") {
                    self.tell(&format!("/plain {s}"));
                } else if let Some(s) = line.strip_prefix("older ") {
                    self.tell(&format!("/older {s}"));
                } else if let Some(s) = line.strip_prefix("carry ") {
                    self.carry(s, false);
                    if self.sheet.is_some() {
                        return;
                    }
                } else if let Some(s) = line.strip_prefix("carry! ") {
                    self.carry(s, true);
                } else if let Some(n) = line.strip_prefix("view ") {
                    self.tell(&format!("/view {n}"));
                } else if let Some(n) = line.strip_prefix("save ") {
                    self.tell(&format!("/get {n}"));
                } else if let Some(s) = line.strip_prefix("type ") {
                    self.put(s);
                } else if let Some(n) = line.strip_prefix("device ").and_then(|n| n.parse().ok()) {
                    if let Some(keys) = &mut self.keys {
                        keys.at = n;
                        if keys.list.get(n).is_some_and(|k| k.state == "not verified") {
                            self.choose(KeyCode::Enter);
                        }
                    }
                } else if let Some(s) = line.strip_prefix("quit ") {
                    self.tell(s);
                } else if let Some((name, id)) = line.strip_prefix("hit ").and_then(|s| s.split_once('\t')) {
                    self.reveal(name, id, false);
                } else if let Some((name, id)) = line.strip_prefix("hit! ").and_then(|s| s.split_once('\t')) {
                    self.reveal(name, id, true);
                }
            }
        }
        if !line.starts_with('/') {
            return self.close();
        }
        if !line.ends_with(' ') {
            return self.run(line);
        }
        self.stop_edit();
        if !self.input.is_empty() {
            self.past.push(self.input.drain(..).collect());
        }
        self.back = self.past.len();
        self.input = line.chars().collect();
        self.cursor = self.input.len();
        self.type_again();
    }

    fn sheet(&mut self, code: KeyCode) {
        let Some(sheet) = &mut self.sheet else { return };
        let Some(last) = sheet.list.len().checked_sub(1) else { return self.close() };
        sheet.at = match code {
            KeyCode::Up | KeyCode::Left | KeyCode::Char('k' | 'h') => sheet.at.saturating_sub(1),
            KeyCode::Down | KeyCode::Right | KeyCode::Tab | KeyCode::Char('j' | 'l') => (sheet.at + 1).min(last),
            KeyCode::PageUp => sheet.at.saturating_sub(10),
            KeyCode::PageDown => (sheet.at + 10).min(last),
            KeyCode::Enter if !sheet.list[sheet.at].2.is_empty() => {
                let line = sheet.list[sheet.at].2.clone();
                self.sheet = None;
                return self.act(&line);
            }
            KeyCode::Esc | KeyCode::Char('q') => return self.close(),
            _ => sheet.at,
        };
        self.taste();
    }

    fn taste(&mut self) {
        if let Some(name) = self.sheet.as_ref().and_then(|s| s.list[s.at].2.strip_prefix("/theme ")) {
            self.theme = THEMES.iter().position(|t| t.name == name).unwrap_or(0);
        }
    }

    pub fn hover(&mut self, x: u16, y: u16) -> bool {
        let on = |app: &Self| app.buttons.iter().rposition(|b| app.point.is_some_and(|p| b.0.contains(p)));
        let old = on(self);
        self.point = Some(Position::new(x, y));
        let new = on(self);
        let line = new.map(|n| self.buttons[n].1.clone());
        if let Some(s) = self.sheet.as_mut().filter(|s| s.ask.is_empty() && old != new)
            && let Some(at) = s.list.iter().position(|e| Some(&e.2) == line.as_ref())
        {
            s.at = at;
            self.taste();
        }
        old != new
    }

    fn jumps(&self) -> Vec<usize> {
        let want = self.find.to_lowercase();
        let hit = |i: &usize| {
            let Some(c) = self.chats.iter().chain(&self.closed).nth(*i) else { return false };
            c.name.contains(&want) || self.name(&c.name).to_lowercase().contains(&want)
        };
        let mut all: Vec<usize> = (0..self.chats.len() + self.closed.len()).filter(hit).collect();
        all.sort_by_key(|&i| self.chats.get(i).is_none_or(|c| c.unread == 0));
        all
    }

    pub fn menu(&self) -> Vec<(String, String)> {
        if self.mode == Mode::Jump {
            let show = |i| {
                let shut = i >= self.chats.len();
                let c: &Chat = if shut { &self.closed[i - self.chats.len()] } else { &self.chats[i] };
                let new = if shut { "closed, ".into() } else if c.unread > 0 { format!("{} new, ", c.unread) } else { String::new() };
                (self.name(&c.name).to_string(), format!("{new}{}", c.name))
            };
            return self.jumps().into_iter().map(show).collect();
        }
        if let Some(at) = self.colon() {
            let want: String = self.input[at + 1..self.cursor].iter().collect::<String>().to_lowercase();
            let (first, rest): (Vec<&(&str, &str)>, Vec<_>) = EMOJI.iter().filter(|e| e.0.contains(&want)).partition(|e| e.0.starts_with(&want));
            return first.into_iter().chain(rest).map(|e| (e.1.into(), e.0.into())).collect();
        }
        let typed: String = self.input.iter().collect();
        if self.page.is_some() || self.edit.is_some() || self.mode != Mode::Insert || self.back < self.past.len() || !typed.starts_with('/') {
            return Vec::new();
        }
        let themes = THEMES.iter().map(|t| (format!("/theme {}", t.name), String::new()));
        let all = COMMANDS.iter().map(|c| (c.0.into(), c.2.into())).chain(themes.filter(|_| typed.contains(' ')));
        all.filter(|c: &(String, String)| c.0.starts_with(&typed)).collect()
    }

    fn colon(&self) -> Option<usize> {
        if self.page.is_some() || self.mode != Mode::Insert || self.back < self.past.len() {
            return None;
        }
        let from = self.input[..self.cursor].iter().rposition(|c| !c.is_alphabetic())?;
        let clear = from == 0 || self.input[from - 1].is_whitespace();
        (self.input[from] == ':' && clear && self.cursor - from > 2).then_some(from)
    }

    fn fill(&mut self) -> bool {
        let menu = self.menu();
        let Some((s, _)) = menu.get(self.pick.min(menu.len().saturating_sub(1))) else { return false };
        if let Some(at) = self.colon() {
            self.input.splice(at..self.cursor, s.chars().chain([' ']));
            self.cursor = at + s.chars().count() + 1;
            self.pick = 0;
            return true;
        }
        self.input = format!("{s} ").chars().collect();
        self.cursor = self.input.len();
        self.pick = 0;
        true
    }

    fn complete(&mut self) {
        if self.fill() {
            return;
        }
        let before: String = self.command().chars().chain(self.input[..self.cursor].iter().copied()).collect();
        let file = before.strip_prefix("/send ").filter(|r| !address(r.split(' ').next().unwrap_or("")));
        let (word, found): (String, Vec<String>) = if let Some(path) = file.or(before.strip_prefix("/picture ")) {
            let (dir, name) = path.rsplit_once('/').map_or(("", path), |(a, b)| (&path[..a.len() + 1], b));
            let list = std::fs::read_dir(real(if dir.is_empty() { "." } else { dir })).into_iter().flatten().flatten();
            let list = list.filter_map(|e| {
                let n = e.file_name().into_string().ok()?;
                let shown = n.starts_with(name) && (!n.starts_with('.') || name.starts_with('.'));
                let end = if e.path().is_dir() { "/" } else { "" };
                shown.then(|| format!("{dir}{n}{end}"))
            });
            (path.into(), list.collect())
        } else {
            let word = before.rsplit([' ', '\n']).next().unwrap_or("").to_string();
            let chats = self.chats[1..].iter().map(|c| c.name.as_str());
            let c = &self.chats[self.at];
            let people = c.lines.iter().filter(|l| c.group && !l.mine && !l.note).map(|l| self.name(&l.who).trim_start_matches(if c.public { "~" } else { "" }));
            let full = |l: &Entry| if c.public { l.who.trim_start_matches('~').to_string() } else { short(&l.who).into() };
            let called = c.lines.iter().filter(|l| c.group && word.starts_with('@') && !l.mine && !l.note).map(|l| format!("@{} ", full(l)));
            let called: Vec<String> = called.filter(|n| n.starts_with(&word)).collect();
            let mut found: Vec<String> = people.chain(chats).filter(|n| n.starts_with(&word)).map(|n| format!("{n} ")).chain(called).collect();
            found.sort();
            found.dedup();
            (word, found)
        };
        let Some(one) = found.first() else { return };
        let same = found.iter().fold(one.chars().count(), |n, f| {
            n.min(one.chars().zip(f.chars()).take_while(|(a, b)| a == b).count())
        });
        if found.len() > 1 && same == word.chars().count() {
            let mut names: Vec<&str> = found.iter().map(|f| f.trim_end()).collect();
            names.sort();
            names.truncate(12);
            self.status = names.join("  ");
            return;
        }
        let at = self.cursor - word.chars().count();
        self.input.splice(at..self.cursor, one.chars().take(same));
        self.cursor = at + same;
    }

    fn scroll(&mut self, by: isize) {
        let most = draw::total(&self.chats[self.at], self.size.0).saturating_sub(self.size.1);
        let c = &mut self.chats[self.at];
        c.scroll = c.scroll.min(most).saturating_add_signed(by).min(most);
    }

    fn select(&mut self, up: bool) {
        let (width, high) = self.size;
        let c = &mut self.chats[self.at];
        if c.lines.is_empty() || width.width == 0 {
            return;
        }
        let (tops, all) = (draw::tops(c, width), draw::total(c, width));
        let seen = tops.iter().rposition(|t| all - t > c.scroll).unwrap_or(0);
        let at = match c.pick {
            Some(p) if up => p.saturating_sub(1),
            Some(p) => (p + 1).min(c.lines.len() - 1),
            None => seen,
        };
        let from = all - tops[at];
        let to = from - draw::height(c, at, width);
        c.scroll = c.scroll.max(from.saturating_sub(high)).min(to);
        c.pick = Some(at);
    }

    fn picked(&self) -> Option<&Entry> {
        let c = &self.chats[self.at];
        c.lines.get(c.pick?)
    }

    fn reply(&mut self) {
        let Some(l) = self.picked().filter(|l| !l.note) else { return };
        let c = &self.chats[self.at];
        let who = match (c.group, l.mine) {
            (false, _) => String::new(),
            _ if c.public => l.who.strip_prefix('~').map_or(String::new(), |n| format!("{n}: ")),
            (_, true) => format!("{}: ", short(&self.me)),
            _ => format!("{}: ", short(&l.who)),
        };
        let text = l.text.split('\x0b').filter(|t| !t.starts_with('>')).take(3).collect::<Vec<_>>().join("\n> ");
        let long = text.chars().count() > 200;
        let text: String = text.chars().take(200).collect();
        let quote = format!("> {who}{text}{}\n", if long { "..." } else { "" });
        let answer = (self.chats[self.at].name.clone(), quote.clone(), format!("\x05{}{}", l.mine as u8, l.id));
        self.answer = Some(answer).filter(|_| !l.fixed());
        self.stop_edit();
        self.input.splice(0..0, quote.chars());
        self.cursor = self.input.len();
        self.type_again();
    }

    fn type_again(&mut self) {
        self.mode = Mode::Insert;
        self.chats[self.at].pick = None;
    }

    fn unread(&mut self) {
        let count = self.chats.len();
        let next = (1..count).map(|i| (self.at + i) % count).find(|&i| self.chats[i].unread > 0);
        match next {
            Some(at) => self.go(at),
            None => self.status = "nothing new".into(),
        }
    }

    fn search(&mut self, up: bool) {
        if self.find.is_empty() || self.size.0.width == 0 {
            return;
        }
        let want = self.find.to_lowercase();
        let c = &self.chats[self.at];
        let tops = draw::tops(c, self.size.0);
        let all = draw::total(c, self.size.0);
        let place = |i: usize| (all - tops[i]).saturating_sub(self.size.1 / 2 + 1).min(all.saturating_sub(self.size.1));
        let mut hits = (0..c.lines.len()).filter(|&i| c.lines[i].text.to_lowercase().contains(&want));
        let hit = match up {
            true => hits.rfind(|&i| place(i) > c.scroll || (c.scroll == 0 && place(i) == 0)),
            false => hits.find(|&i| place(i) < c.scroll),
        };
        match hit {
            Some(i) => {
                let to = place(i);
                self.chats[self.at].scroll = to;
                self.scroll(0);
            }
            None => self.status = format!("no more \"{}\"", self.find),
        }
    }

    fn recall(&mut self, back: usize) {
        self.back = back;
        self.input = self.past.get(back).map(|s| s.chars().collect()).unwrap_or_default();
        self.cursor = self.input.len();
    }

    pub fn term(&mut self, e: Event) {
        match e {
            Event::FocusGained => {
                self.uncovered = true;
                self.focus = true;
                self.read();
            }
            Event::FocusLost => self.focus = false,
            Event::Resize(..) => self.again(),
            Event::Paste(_) if self.page.as_ref().is_some_and(|p| p.typing.is_none()) => {}
            Event::Paste(s) if self.keys.is_some() || self.view.is_some() => s.chars().for_each(|c| {
                if self.keys.as_ref().is_some_and(|k| k.ask.is_some()) && (c == ' ' || c.is_ascii_alphanumeric()) {
                    self.choose(KeyCode::Char(c));
                }
            }),
            Event::Paste(s) => {
                let s = s.replace("\r\n", "\n").replace('\r', "\n");
                let s = s.trim_end().chars().map(|c| if c.is_control() && c != '\n' { ' ' } else { c });
                let s: String = s.collect();
                let bare = self.input.is_empty() && self.at > 0 && self.page.is_none() && self.sheet.is_none();
                match self.mode {
                    Mode::Find | Mode::Jump => self.find.push_str(&s),
                    _ => match dropped(&s).filter(|_| bare) {
                        Some(path) => {
                            let list = vec![item("send it", "", format!("/send {path}")), item("only the text", "", format!("type {s}")), item("not now", "", "keep")];
                            let ask = format!("send this file to {}?", self.name(&self.chats[self.at].name));
                            let about = path.rsplit_once('/').map_or(String::new(), |(dir, name)| format!("{name}\nfrom {dir}/"));
                            self.sheet = Some(Sheet { title: "a file".into(), ask, about, at: 0, list });
                        }
                        None => self.put(&s),
                    },
                }
            }
            Event::Mouse(m) if self.hold.is_some() && matches!(m.kind, MouseEventKind::Drag(_) | MouseEventKind::Up(_)) => {
                self.drag(m.column, m.row, matches!(m.kind, MouseEventKind::Up(_)))
            }
            Event::Mouse(m) if m.kind == MouseEventKind::Down(MouseButton::Left) && self.buttons.iter().any(|b| b.0.contains((m.column, m.row).into())) => {
                let hit = self.buttons.iter().rfind(|b| b.0.contains((m.column, m.row).into()));
                let line = hit.map(|b| b.1.clone()).unwrap_or_default();
                let early = line.starts_with("/answer") && self.rung.is_some_and(|t| t.elapsed() < Duration::from_millis(CALM));
                if !line.is_empty() && !early {
                    self.sheet = None;
                    self.theme = self.saved();
                    self.act(&line);
                }
            }
            Event::Mouse(m) if self.sheet.is_none() && self.view.is_some() => match m.kind {
                MouseEventKind::ScrollUp => (0..3).for_each(|_| self.leaf(KeyCode::Up)),
                MouseEventKind::ScrollDown => (0..3).for_each(|_| self.leaf(KeyCode::Down)),
                _ => {}
            },
            Event::Mouse(m) if self.sheet.is_some() => match m.kind {
                MouseEventKind::ScrollUp => self.sheet(KeyCode::Up),
                MouseEventKind::ScrollDown => self.sheet(KeyCode::Down),
                MouseEventKind::Down(_) => self.close(),
                _ => {}
            },
            Event::Mouse(m) if self.keys.is_none() && self.page.is_none() => match m.kind {
                MouseEventKind::Down(_) if self.other.contains((m.column, m.row).into()) => {
                    if let Some(at) = self.beside {
                        self.go(at);
                    }
                }
                MouseEventKind::ScrollUp => self.scroll(3),
                MouseEventKind::ScrollDown => self.scroll(-3),
                MouseEventKind::Down(MouseButton::Right) if self.seen.0.contains((m.column, m.row).into()) => {
                    let hit = self.seen.1.get((self.seen.0.bottom() - 1 - m.row) as usize).map(|s| s.0);
                    if hit.is_some() {
                        self.chats[self.at].pick = hit;
                        self.message();
                    }
                    if self.sheet.is_none() && self.mode == Mode::Insert {
                        self.chats[self.at].pick = None;
                    }
                }
                MouseEventKind::Down(MouseButton::Left) if self.rows.0.contains((m.column, m.row).into()) => {
                    self.go(self.rows.1 + ((m.row - self.rows.0.y) / self.rows.2) as usize)
                }
                MouseEventKind::Down(MouseButton::Left) if self.seen.0.contains((m.column, m.row).into()) => {
                    self.hold = draw::place(self, m.column, m.row).map(|p| [p, p]);
                }
                _ => {}
            },
            Event::Key(k) if k.kind != KeyEventKind::Release => self.key(k.code, k.modifiers),
            _ => {}
        }
    }

    fn put(&mut self, s: &str) {
        self.mode = Mode::Insert;
        self.input.splice(self.cursor..self.cursor, s.chars());
        self.cursor += s.chars().count();
    }

    fn visit(&mut self, url: &str) {
        if let Some(n) = url.strip_prefix('\x01') {
            return self.offer(n.parse().ok());
        }
        self.status = format!("opening {url}");
        self.tell(&format!("/visit {url}"));
    }

    fn key(&mut self, code: KeyCode, with: KeyModifiers) {
        let busy = self.sheet.is_some() || self.keys.is_some() || self.page.is_some() || self.view.is_some();
        let plain = matches!(code, KeyCode::Char(_)) && !with.intersects(KeyModifiers::CONTROL | KeyModifiers::ALT);
        let (mut code, mut with) = (code, with);
        if !plain || (self.mode == Mode::Normal && !busy) {
            let name = spell(code, with);
            match self.binds().into_iter().find(|b| b.0 == name).map(|b| b.1) {
                Some(to) if to.starts_with('/') => {
                    let bare = COMMANDS.iter().any(|c| c.0 == to && c.2.split(' ').next().is_some_and(|w| w.ends_with(':')));
                    return match busy {
                        true => {}
                        false => self.act(&if bare { to + " " } else { to }),
                    };
                }
                Some(to) => match unspell(&to).filter(|_| to != "none") {
                    Some(k) => (code, with) = k,
                    None => return,
                },
                None => {}
            }
        }
        let ctrl = with.contains(KeyModifiers::CONTROL);
        let half = (self.size.1 / 2).max(1) as isize;
        let count = self.chats.len();
        match code {
            KeyCode::Char('q') if ctrl => match self.sheet.as_ref().is_some_and(|s| s.list.iter().any(|i| i.2.starts_with("quit"))) {
                true => self.quit = true,
                false => self.part("quit"),
            },
            KeyCode::Char('l') if ctrl => self.locked = true,
            KeyCode::Char('y') if ctrl && self.ringing() => self.run("/answer"),
            KeyCode::Char('x') if ctrl && self.call.is_some() => self.run("/hangup"),
            KeyCode::Char('t') if ctrl && self.call.is_some() => self.run("/mic"),
            KeyCode::Char('x') if ctrl && self.record.is_some() => self.run("/record off"),
            _ if self.sheet.is_some() => self.sheet(code),
            _ if self.view.is_some() => self.leaf(code),
            _ if self.keys.is_some() => self.choose(code),
            _ if self.page.is_some() => self.settings(code, with),
            KeyCode::Char('k') if ctrl => {
                self.type_again();
                self.find.clear();
                self.pick = 0;
                self.mode = Mode::Jump;
            }
            KeyCode::Char('o') if ctrl => self.sheet = Some(self.actions()),
            KeyCode::Char('r') if ctrl && matches!(self.mode, Mode::Insert | Mode::Normal) => self.run("/record"),
            KeyCode::Char('a') if with.contains(KeyModifiers::ALT) => self.unread(),
            KeyCode::Char('s') if with.contains(KeyModifiers::ALT) => match self.beside {
                Some(at) => self.go(at),
                None => self.split(),
            },
            KeyCode::Char('n') if ctrl => self.go((self.at + 1) % count),
            KeyCode::Char('p') if ctrl => self.go((self.at + count - 1) % count),
            KeyCode::Char(c @ '0'..='9') if with.contains(KeyModifiers::ALT) => self.go(c as usize - '0' as usize),
            KeyCode::PageUp => self.scroll(half * 2 - 1),
            KeyCode::PageDown => self.scroll(1 - half * 2),
            _ => match self.mode {
                Mode::Insert => self.insert(code, ctrl, with.contains(KeyModifiers::ALT)),
                Mode::Normal => self.normal(code, ctrl, half),
                Mode::Jump => match code {
                    KeyCode::Enter => {
                        let all = self.jumps();
                        if let Some(&at) = all.get(self.pick.min(all.len().saturating_sub(1))) {
                            self.mode = Mode::Insert;
                            let name = at.checked_sub(self.chats.len()).map(|i| self.closed[i].name.clone());
                            let at = name.map_or(at, |n| self.open(&n, false));
                            self.go(at);
                        }
                    }
                    KeyCode::Esc => self.mode = Mode::Insert,
                    KeyCode::Up => self.pick = self.pick.saturating_sub(1),
                    KeyCode::Down => self.pick = (self.pick + 1).min(self.jumps().len().saturating_sub(1)),
                    KeyCode::Backspace => {
                        self.find.pop();
                    }
                    KeyCode::Char(c) if !ctrl => {
                        self.find.push(c);
                        self.pick = 0;
                    }
                    _ => {}
                },
                Mode::Find => match code {
                    KeyCode::Enter => {
                        self.mode = Mode::Normal;
                        self.search(true);
                    }
                    KeyCode::Esc => self.mode = Mode::Normal,
                    KeyCode::Backspace => {
                        self.find.pop();
                    }
                    KeyCode::Char(c) if !ctrl => self.find.push(c),
                    _ => {}
                },
            },
        }
    }

    fn command(&self) -> String {
        match &self.page {
            Some(p) if p.typing.is_some() => format!("/{} ", SETTINGS[p.at].0),
            _ => String::new(),
        }
    }

    fn settings(&mut self, code: KeyCode, with: KeyModifiers) {
        let command = self.command();
        let Some(page) = &mut self.page else { return };
        let key = SETTINGS[page.at].0;
        if page.typing.is_some() {
            if !matches!(code, KeyCode::Enter | KeyCode::Esc) {
                return self.insert(code, with.contains(KeyModifiers::CONTROL), with.contains(KeyModifiers::ALT));
            }
            let old = page.typing.take().unwrap_or_default();
            if code == KeyCode::Enter && matches!(key, "fullname" | "website" | "email" | "about") {
                let value: String = self.input.iter().filter(|c| !c.is_control()).take(200).collect();
                self.change(key, value.trim());
            } else if code == KeyCode::Enter {
                self.input.splice(0..0, command.chars());
                self.submit();
            }
            self.input = old;
            self.cursor = self.input.len();
            return;
        }
        let choice = page.choice;
        let all = self.choices(key);
        let Some(page) = &mut self.page else { return };
        if let Some(now) = choice {
            page.choice = match code {
                KeyCode::Right | KeyCode::Down | KeyCode::Char('l' | 'j' | ' ') => Some((now + 1) % all.len()),
                KeyCode::Left | KeyCode::Up | KeyCode::Char('h' | 'k') => Some((now + all.len() - 1) % all.len()),
                KeyCode::Enter | KeyCode::Esc => None,
                _ => Some(now),
            };
            if code == KeyCode::Enter {
                self.change(key, &all[now]);
            }
            return;
        }
        let step = match code {
            KeyCode::Up | KeyCode::Char('k') => return page.at = page.at.saturating_sub(1),
            KeyCode::Down | KeyCode::Char('j') => return page.at = (page.at + 1).min(SETTINGS.len() - 1),
            KeyCode::Esc | KeyCode::Char('q') => return self.page = None,
            _ if key == "passphrase" => return,
            KeyCode::Enter if key == "second" => return (self.locked, self.second) = (true, true),
            _ if key == "second" => return,
            KeyCode::Enter | KeyCode::Char(' ') if all.is_empty() => {
                page.typing = Some(std::mem::take(&mut self.input));
                self.input = if matches!(key, "nick" | "fullname" | "website" | "email" | "about") { self.option(key).chars().collect() } else { Vec::new() };
                self.cursor = self.input.len();
                self.mode = Mode::Insert;
                return;
            }
            _ if all.is_empty() => return,
            KeyCode::Enter | KeyCode::Char(' ' | 'l') | KeyCode::Right => 1,
            KeyCode::Left | KeyCode::Char('h') => all.len() - 1,
            _ => return,
        };
        let now = all.iter().position(|c| *c == self.option(key)).unwrap_or(0);
        let next = (now + step) % all.len();
        match key {
            "history" => self.page = Some(Page { at: SETTINGS.iter().position(|s| s.0 == key).unwrap_or(0), typing: None, choice: Some(next) }),
            _ => self.change(key, &all[next]),
        }
    }

    fn choose(&mut self, code: KeyCode) {
        let Some(keys) = &mut self.keys else { return };
        let last = keys.list.len().saturating_sub(1);
        if let Some(ask) = &mut keys.ask {
            match code {
                KeyCode::Char(c) if c.is_ascii_alphanumeric() && ask.typed.len() < 60 => ask.typed.push(c.to_ascii_lowercase()),
                KeyCode::Char(' ') | KeyCode::Tab if !ask.typed.is_empty() && !ask.typed.ends_with(' ') => {
                    let from = ask.typed.rfind(' ').map_or(0, |n| n + 1);
                    if let Some(word) = words::whole(&ask.typed[from..]) {
                        ask.typed.replace_range(from.., word);
                    }
                    ask.typed.push(' ');
                }
                KeyCode::Backspace => {
                    ask.typed.pop();
                }
                KeyCode::Esc => keys.ask = None,
                KeyCode::Enter => {
                    let key = &keys.list[keys.at];
                    let want: String = ask.groups.iter().filter_map(|g| key.print.get(g * 8..g * 8 + 8)).collect();
                    let Some(heard) = words::hear(&ask.typed) else {
                        ask.wrong = "type both, three words each. look for a typo";
                        return;
                    };
                    if want.len() != 16 || heard != want.to_lowercase() {
                        ask.wrong = "not the same. if it stays like this, it is not their device";
                        return ask.typed.clear();
                    }
                    let (who, owner, print) = (keys.who.clone(), key.who.clone(), key.print.clone());
                    keys.ask = None;
                    self.tell(&format!("/verify {owner} {print}"));
                    self.tell(&format!("/keys {who}"));
                    self.look(&owner);
                }
                _ => {}
            }
            return;
        }
        match code {
            KeyCode::Up | KeyCode::Char('k') => keys.at = keys.at.saturating_sub(1),
            KeyCode::Down | KeyCode::Char('j') => keys.at = (keys.at + 1).min(last),
            KeyCode::Esc | KeyCode::Char('q') => self.keys = None,
            KeyCode::Tab => keys.letters = !keys.letters,
            KeyCode::Enter => match keys.list.get(keys.at) {
                Some(k) if k.state == "not verified" => {
                    let (mut dice, count) = ([0; 2], (k.print.len() / 8).max(2));
                    if File::open("/dev/urandom").and_then(|mut f| f.read_exact(&mut dice)).is_err() {
                        return;
                    }
                    let first = dice[0] as usize % count;
                    let mut groups = [first, (first + 1 + dice[1] as usize % (count - 1)) % count];
                    groups.sort();
                    keys.ask = Some(Ask { groups, typed: String::new(), wrong: "" });
                }
                Some(k) if k.state == "verified" => {
                    let s = format!("/unverify {} {}\n/keys {}", k.who, k.print, keys.who);
                    self.tell(&s);
                }
                _ => {}
            },
            _ => {}
        }
    }

    fn normal(&mut self, code: KeyCode, ctrl: bool, half: isize) {
        let count = self.chats.len();
        match code {
            KeyCode::Char('d') if ctrl => self.scroll(-half),
            KeyCode::Char('u') if ctrl => self.scroll(half),
            _ if ctrl => {}
            KeyCode::Enter if self.picked().is_some_and(|l| !l.note) => self.message(),
            KeyCode::Char('i' | 'a') | KeyCode::Enter => self.type_again(),
            KeyCode::Char('j') | KeyCode::Down => self.select(false),
            KeyCode::Char('k') | KeyCode::Up => self.select(true),
            KeyCode::Char('u') => self.unread(),
            KeyCode::Char('r') => self.reply(),
            KeyCode::Char('e') => self.start_edit(),
            KeyCode::Char('y') => self.copy(),
            KeyCode::Char('x') => self.unsend(),
            KeyCode::Char('o') => self.follow(),
            KeyCode::Char('+') => self.react(""),
            KeyCode::Char('f') => self.forward(""),
            KeyCode::Char('p') => self.pinned(),
            KeyCode::Char('g') => {
                self.chats[self.at].pick = None;
                self.scroll(isize::MAX);
            }
            KeyCode::Char('G') => {
                self.chats[self.at].pick = None;
                self.chats[self.at].scroll = 0;
            }
            KeyCode::Char('J') => self.go((self.at + 1) % count),
            KeyCode::Char('K') => self.go((self.at + count - 1) % count),
            KeyCode::Char('n') => self.search(true),
            KeyCode::Char('N') => self.search(false),
            KeyCode::Char('/') => {
                self.find.clear();
                self.mode = Mode::Find;
            }
            KeyCode::Char(':') => {
                self.input = vec!['/'];
                self.cursor = 1;
                self.type_again();
            }
            _ => {}
        }
    }

    fn insert(&mut self, code: KeyCode, ctrl: bool, alt: bool) {
        let menu = self.menu();
        let typed: String = self.input.iter().collect();
        match code {
            KeyCode::Enter if alt => {
                self.input.insert(self.cursor, '\n');
                self.cursor += 1;
            }
            KeyCode::Enter if !menu.is_empty() && !menu.iter().any(|m| m.0 == typed) => {
                self.fill();
            }
            KeyCode::Enter => self.submit(),
            KeyCode::Up if !menu.is_empty() => self.pick = self.pick.min(menu.len() - 1).saturating_sub(1),
            KeyCode::Down if !menu.is_empty() => self.pick = (self.pick + 1).min(menu.len() - 1),
            KeyCode::Esc if self.edit.is_some() => {
                self.stop_edit();
            }
            KeyCode::Esc => self.mode = Mode::Normal,
            KeyCode::Tab => self.complete(),
            KeyCode::Up if self.back > 0 => self.recall(self.back - 1),
            KeyCode::Down if self.back < self.past.len() => self.recall(self.back + 1),
            KeyCode::Left => self.cursor = self.cursor.saturating_sub(1),
            KeyCode::Right => self.cursor = (self.cursor + 1).min(self.input.len()),
            KeyCode::Home => self.cursor = 0,
            KeyCode::End => self.cursor = self.input.len(),
            KeyCode::Char('a') if ctrl => self.cursor = 0,
            KeyCode::Char('e') if ctrl => self.cursor = self.input.len(),
            KeyCode::Char('u') if ctrl => {
                self.input.drain(..self.cursor);
                self.cursor = 0;
            }
            KeyCode::Char('w') if ctrl => {
                let end = self.input[..self.cursor].iter().rposition(|c| *c != ' ').map_or(0, |i| i + 1);
                let from = self.input[..end].iter().rposition(|c| *c == ' ').map_or(0, |i| i + 1);
                self.input.drain(from..self.cursor);
                self.cursor = from;
            }
            KeyCode::Backspace if self.cursor > 0 => {
                self.cursor -= 1;
                self.input.remove(self.cursor);
            }
            KeyCode::Delete if self.cursor < self.input.len() => {
                self.input.remove(self.cursor);
            }
            KeyCode::Char(c) if !ctrl && !alt => {
                self.input.insert(self.cursor, c);
                self.cursor += 1;
                self.back = self.past.len();
                self.pick = 0;
            }
            _ => {}
        }
    }
}
