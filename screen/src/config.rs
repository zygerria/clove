use ratatui_core::style::Color;

#[derive(Clone, Copy)]
pub struct Theme {
    pub name: &'static str,
    pub about: &'static str,
    pub accent: Color,
    pub dim: Color,
    pub warn: Color,
    pub mark: Color,
    pub rise: Color,
    pub text: Color,
    pub back: Color,
    pub people: &'static [u8],
}

const fn theme(name: &'static str, about: &'static str, main: [u8; 5], people: &'static [u8]) -> Theme {
    let [accent, dim, warn, mark] = [Color::Indexed(main[0]), Color::Indexed(main[1]), Color::Indexed(main[2]), Color::Indexed(main[3])];
    let rise = if main[4] == main[3] { Color::Reset } else { Color::Indexed(main[4]) };
    Theme { name, about, accent, dim, warn, mark, rise, text: Color::Reset, back: Color::Reset, people }
}

const fn on(text: u8, back: u8, theme: Theme) -> Theme {
    Theme { text: Color::Indexed(text), back: Color::Indexed(back), ..theme }
}

const BRIGHT: &[u8] = &[74, 78, 108, 110, 114, 139, 143, 146, 151, 175, 176, 179, 181, 186, 216];
pub const DARK: &[u8] = &[22, 24, 25, 54, 55, 58, 88, 89, 94, 95, 125, 130];

pub const THEMES: &[Theme] = &[
    theme("clove", "warm orange", [173, 245, 167, 238, 235], BRIGHT),
    theme("terminal", "the colours your terminal already uses", [14, 8, 9, 8, 8], &[2, 3, 5, 6, 10, 11, 13, 14]),
    theme("forest", "soft green", [108, 245, 173, 238, 235], BRIGHT),
    theme("ocean", "light blue", [74, 245, 173, 238, 235], BRIGHT),
    theme("rose", "pink", [175, 245, 167, 238, 235], BRIGHT),
    theme("violet", "purple", [140, 245, 167, 238, 235], BRIGHT),
    theme("plain", "no colours", [252, 245, 167, 238, 235], &[250]),
    on(40, 232, theme("phosphor", "an old green monitor", [46, 34, 226, 22, 234], &[40, 41, 76, 77, 82, 83, 112, 118, 120, 154])),
    on(214, 232, theme("amber", "an old orange monitor", [220, 136, 203, 238, 235], &[172, 178, 179, 208, 215, 220, 221, 222])),
    on(189, 233, theme("neon", "a city at night", [201, 103, 220, 238, 235], &[51, 81, 87, 123, 141, 207, 213, 219, 227])),
    on(152, 17, theme("abyss", "deep under water", [80, 73, 215, 24, 18], &[79, 86, 115, 116, 117, 122, 153, 159, 186])),
    on(223, 233, theme("ember", "what is left of a fire", [208, 138, 220, 52, 235], &[173, 174, 180, 203, 209, 214, 216, 222])),
    on(237, 230, theme("paper", "ink on old paper, for bright rooms", [24, 241, 124, 180, 187], DARK)),
    theme("light", "for terminals with a white background", [130, 243, 124, 252, 255], DARK),
];
pub const BUD: [&str; 4] = [".aa.", "aaaa", "bbbb", ".bb."];
pub const ACCENTS: &[(&str, u8, u8)] = &[
    ("red", 203, 160),
    ("orange", 173, 130),
    ("yellow", 179, 94),
    ("green", 108, 22),
    ("cyan", 73, 23),
    ("blue", 74, 24),
    ("purple", 140, 54),
    ("pink", 175, 125),
    ("white", 252, 238),
];
pub const LOGO: &[&str] = &[
    ".....aaa.....",
    "...aaaaaaa...",
    "..aaaaaaaaa..",
    "..aaaaaaaaa..",
    "b.aaaaaaaaa.b",
    "bb.aaaaaaa.bb",
    "bbbbaaaaabbbb",
    ".bbbbbbbbbbb.",
    "..bbbbbbbbb..",
    "...bbbbbbb...",
    "....bbbbb....",
    "....bbbbb....",
    "....bbbbb....",
    ".....bbb.....",
    ".....bbb.....",
    ".....bbb.....",
];
pub const LIST: [u16; 3] = [31, 24, 42];
pub const ASKED: usize = 50;
pub const FOUND: usize = 50;
pub const SPLIT: u16 = 80;
pub const PICTURE: (u16, u16) = (8, 4);
pub const SMALL: (u16, u16) = (4, 2);
pub const SLOTS: usize = 48;
pub const GUTTER: usize = 5;
pub const TIME: usize = 6;
pub const READ: [usize; 3] = [96, 72, usize::MAX];
pub const KEEP: usize = 2000;
pub const LONG: usize = 65536;
pub const CUT: &str = "\x0b(too long, the rest is not shown)";
pub const FORWARD: usize = 60000;
pub const MARKS: usize = 1000;
pub const LINKS: usize = 256;
pub const WAVE: usize = 40;
pub const MUTE: u16 = 18;
pub const ROOMY: u16 = 30;
pub const BAR: usize = 20;
pub const CALM: u64 = 500;
pub const HUGE: u64 = 1 << 26;
pub const QUALITY: [(&str, &str); 3] = [("smooth", "for films and games"), ("sharp", "for reading, fewer pictures"), ("light", "for a slow connection")];
