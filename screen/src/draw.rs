use crate::app::{App, Chat, Entry, HOME, Item, Key, Mode, PARTS, Route, SETTINGS, short};
use crate::config::*;
use crate::{picture, words};
use image::RgbImage;
use ratatui_core::terminal::Frame;
use ratatui_core::layout::{Constraint, Layout, Position, Rect};
use ratatui_core::style::{Color, Modifier, Style, Stylize};
use ratatui_core::symbols::border;
use ratatui_core::text::{Line, Span};
use ratatui_widgets::block::Block;
use ratatui_widgets::borders::BorderType;
use ratatui_widgets::clear::Clear;
use ratatui_widgets::paragraph::Paragraph;
use std::io::Write;
use std::ops::Range;
use unicode_width::{UnicodeWidthChar, UnicodeWidthStr};

fn side(width: usize) -> usize {
    if width < 50 { 0 } else { GUTTER }
}

#[derive(Clone, Copy, Default)]
pub struct Fit {
    pub width: usize,
    pub read: usize,
    pub tight: bool,
}

fn room(fit: Fit) -> usize {
    match side(fit.width) {
        0 => fit.width.max(1),
        pad => (fit.width - pad - TIME).min(fit.read),
    }
}

fn look<W: Write>(app: &App<W>) -> Theme {
    let mut t = THEMES[app.theme];
    if app.option("frames") == "on" {
        t.rise = Color::Reset;
    }
    t.accent = hue(&t, app.option("accent")).unwrap_or(t.accent);
    t
}

fn hue(t: &Theme, name: &str) -> Option<Color> {
    ACCENTS.iter().find(|a| a.0 == name).map(|a| Color::Indexed(if t.people == DARK { a.2 } else { a.1 }))
}

fn green(t: &Theme) -> Color {
    hue(t, "green").unwrap_or(t.accent)
}

fn fill(back: Color) -> Style {
    Style::new().bg(back).fg(over(back)).bold()
}

fn size<T: Copy>(value: &str, all: [T; 3]) -> T {
    all[match value {
        "narrow" => 1,
        "wide" => 2,
        _ => 0,
    }]
}

fn same(c: &Chat, i: usize) -> bool {
    let l = &c.lines[i];
    i > 0 && !l.fresh && !l.text.starts_with("/me ") && c.mark != Some(i) && {
        let before = &c.lines[i - 1];
        before.note == l.note && (l.note || before.mine == l.mine && before.who == l.who)
    }
}

fn cut(s: &str, width: usize) -> String {
    let mut used = 0;
    if s.width() <= width {
        return s.into();
    }
    for (i, c) in s.char_indices().take(width * 8) {
        let end = i + c.len_utf8();
        if s[..end].width() >= width {
            break;
        }
        used = end;
    }
    format!("{}…", &s[..used])
}

fn wrap(text: &str, width: usize) -> Vec<Range<usize>> {
    let (mut out, mut base) = (Vec::new(), 0);
    for part in text.split('\x0b') {
        let (mut from, mut at, mut used) = (base, base, 0);
        for word in part.split_inclusive(' ') {
            if used > 0 && used + word.trim_end().width() > width {
                out.push(from..at);
                (from, used) = (at, 0);
            }
            for c in word.chars() {
                let w = c.width().unwrap_or(0);
                if used + w > width && c != ' ' {
                    out.push(from..at);
                    (from, used) = (at, 0);
                }
                at += c.len_utf8();
                used += w;
            }
        }
        out.push(from..at);
        base += part.len() + 1;
    }
    out
}

pub fn links(text: &str) -> Vec<Range<usize>> {
    let (mut out, mut at) = (Vec::new(), 0);
    while out.len() < LINKS && let Some(i) = text[at..].find("http") {
        let from = at + i;
        let word = text[from..].split(|c: char| c.is_whitespace() || c == '\x0b' || "<>\"".contains(c)).next().unwrap_or("");
        let mut word = word.trim_end_matches(['.', ',', ';', ':', '!', '?', '\'', '*', '~', '`']);
        if word.ends_with(')') && !word.contains('(') {
            word = &word[..word.len() - 1];
        }
        let real = word.strip_prefix("https://").or(word.strip_prefix("http://")).is_some_and(|r| !r.is_empty());
        if real {
            out.push(from..from + word.len());
        }
        at = from + if real { word.len() } else { 4 };
    }
    out
}

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Warn,
    State,
    Link,
    Quote,
    Card,
    Code,
    Bold,
    Italic,
    Struck,
    Me,
}

fn marks(l: &Entry, me: &[&str]) -> (String, Vec<(Range<usize>, Kind)>) {
    let mut out = Vec::new();
    let mut s = String::new();
    if !l.warn.is_empty() {
        s = format!("({}) ", l.warn);
        out.push((0..s.len(), Kind::Warn));
    }
    let start = s.len();
    let text = match l.text.strip_prefix("/me ") {
        Some(rest) if !l.note => format!("* {rest}"),
        _ => l.text.clone(),
    };
    if text != l.text {
        out.push((start..start + text.len(), Kind::Italic));
    }
    s += &text;
    if l.edited {
        out.push((s.len()..s.len() + 8, Kind::State));
        s += "  edited";
    }
    if !l.state.is_empty() {
        out.push((s.len()..s.len() + 2 + l.state.len(), Kind::State));
        s = format!("{s}  {}", l.state);
    }
    if l.note {
        return (s, out);
    }
    if !l.reacts.is_empty() {
        let from = s.len();
        let mut done: Vec<&str> = Vec::new();
        for (_, face) in &l.reacts {
            let count = l.reacts.iter().filter(|r| r.1 == *face).count();
            if !done.contains(&face.as_str()) {
                done.push(face);
                s += &if count > 1 { format!("  {face} {count}") } else { format!("  {face}") };
            }
        }
        out.push((from..s.len(), Kind::State));
    }
    if l.link > 0 {
        out.push((start + if text.starts_with("file ") { 5 } else { 0 }..start + text.len(), Kind::Link));
        return (s, out);
    }
    let links = links(&text);
    let free = |i: usize| !links.iter().any(|r| r.contains(&i));
    let (mut at, mut fence, mut card) = (0, false, 0);
    for line in text.split('\x0b') {
        let whole = start + at..start + at + line.len();
        if line.starts_with("```") {
            fence = !fence;
            out.push((whole, Kind::Code));
        } else if fence {
            out.push((whole, Kind::Code));
        } else if line.starts_with('>') {
            out.push((whole, if card == 1 { Kind::Card } else { Kind::Quote }));
            card = 0;
        } else {
            for (sign, kind) in [('`', Kind::Code), ('*', Kind::Bold), ('_', Kind::Italic), ('~', Kind::Struck)] {
                let mut from = 0;
                while out.len() < MARKS && let Some(a) = line[from..].find(sign).map(|i| i + from) {
                    from = a + 1;
                    let opens = line[..a].chars().next_back().is_none_or(|c| !c.is_alphanumeric());
                    let Some(b) = line[from..].find(sign).map(|i| i + from) else { break };
                    let inside = &line[a + 1..b];
                    let code = || out.iter().any(|m| m.1 == Kind::Code && m.0.contains(&(start + at + a)));
                    if opens && !inside.is_empty() && inside.trim() == inside && free(at + a) && !code() {
                        out.push((start + at + a..start + at + b + 1, kind));
                        from = b + 1;
                    }
                }
            }
        }
        for me in me.iter().filter(|m| !m.is_empty()) {
            for (i, _) in line.to_ascii_lowercase().match_indices(&me.to_ascii_lowercase()) {
                let edge = |c: Option<char>| c.is_none_or(|c| !c.is_alphanumeric());
                if edge(line[..i].chars().next_back()) && edge(line[i + me.len()..].chars().next()) {
                    out.push((start + at + i..start + at + i + me.len(), Kind::Me));
                }
            }
        }
        if !line.starts_with('>') {
            card = links.iter().any(|r| r.start >= at && r.end <= at + line.len()) as u8;
        }
        at += line.len() + 1;
    }
    out.truncate(MARKS);
    out.extend(links.iter().map(|r| (start + r.start..start + r.end, Kind::Link)));
    (s, out)
}

fn held<W: Write>(app: &App<W>, i: usize, end: usize) -> Range<usize> {
    let Some((a, b)) = app.held().filter(|(a, b)| (a.0..=b.0).contains(&i)) else { return 0..0 };
    let from = if i == a.0 { a.1 } else { 0 };
    from..if i == b.0 { b.2.min(end) } else { end }
}

pub fn taken<W: Write>(app: &App<W>) -> String {
    let Some((a, b)) = app.held() else { return String::new() };
    let part = |i: usize| {
        let (text, marks) = marks(app.chats[app.at].lines.get(i)?, &[]);
        let body = marks.iter().find(|m| m.1 == Kind::Warn).map_or(0, |m| m.0.end);
        let end = marks.iter().find(|m| m.1 == Kind::State).map_or(text.len(), |m| m.0.start);
        let r = held(app, i, end);
        text.get(r.start.max(body)..r.end).map(String::from)
    };
    let all: Vec<String> = (a.0..=b.0).filter_map(part).filter(|s| !s.is_empty()).collect();
    all.join("\x0b")
}

pub fn place<W: Write>(app: &App<W>, x: u16, y: u16) -> Option<(usize, usize, usize)> {
    let (area, rows) = &app.seen;
    let up = area.bottom().saturating_sub(y.saturating_add(1)) as usize;
    let (i, r) = rows.get(up.min(rows.len().checked_sub(1)?))?;
    let (text, _) = marks(app.chats[app.at].lines.get(*i)?, &[]);
    let col = (x.saturating_sub(area.x) as usize).checked_sub(side(area.width as usize));
    let (mut at, mut used) = (r.start, 0);
    for c in text.get(r.clone())?.chars() {
        used += c.width().unwrap_or(0);
        match col {
            None => return Some((*i, at, at)),
            Some(col) if used > col => return Some((*i, at, at + c.len_utf8())),
            _ => at += c.len_utf8(),
        }
    }
    Some((*i, at, at))
}

fn blocks(image: &RgbImage, pad: usize) -> Vec<Line<'static>> {
    let shade = |x, y| image.get_pixel_checked(x, y).map_or(Color::Reset, |p| Color::Rgb(p.0[0], p.0[1], p.0[2]));
    let row = |y: u32| {
        let cells = (0..image.width()).map(|x| Span::from("▀").fg(shade(x, y)).bg(shade(x, y + 1)));
        Line::from(std::iter::once(Span::from(" ".repeat(pad))).chain(cells).collect::<Vec<_>>())
    };
    (0..image.height()).step_by(2).map(row).collect()
}

fn small<'a, W: Write>(app: &'a App<W>, who: &str) -> Option<&'a RgbImage> {
    app.tiny.get(who).filter(|_| sharp(app, who))
}

fn half(image: &RgbImage, n: usize) -> Vec<Span<'static>> {
    blocks(image, 0).into_iter().nth(n).map_or(Vec::new(), |l| l.spans)
}

fn sender<'a, W: Write>(app: &'a App<W>, l: &'a Entry) -> &'a str {
    if l.mine { &app.me } else { &l.who }
}

fn art(l: &Entry, width: usize) -> usize {
    l.art.as_ref().filter(|a| a.width() as usize + side(width) <= width).map_or(0, |a| a.height().div_ceil(2) as usize)
}

pub fn height(c: &Chat, i: usize, fit: Fit) -> usize {
    let (l, width) = (&c.lines[i], fit.width);
    let head = !l.note && (side(width) == 0 || !same(c, i));
    let gap = side(width) > 0 && i > 0 && !same(c, i) && !fit.tight;
    wrap(&marks(l, &[]).0, room(fit)).len() + head as usize + gap as usize + l.fresh as usize + art(l, width)
}

pub fn tops(c: &Chat, fit: Fit) -> Vec<usize> {
    let mut at = 0;
    let top = |i: usize| {
        at += (c.mark == Some(i)) as usize;
        let high = height(c, i, fit);
        at += high;
        at - high
    };
    (0..c.lines.len()).map(top).collect()
}

pub fn total(c: &Chat, fit: Fit) -> usize {
    (0..c.lines.len()).map(|i| height(c, i, fit)).sum::<usize>() + c.mark.is_some_and(|m| m < c.lines.len()) as usize
}

fn color(t: &Theme, jid: &str) -> Color {
    let sum = jid.bytes().fold(5381usize, |n, b| n.wrapping_mul(33) ^ b as usize);
    Color::Indexed(t.people[sum % t.people.len()])
}

fn stem(t: &Theme) -> Color {
    match t.accent {
        Color::Indexed(n @ 16..232) => {
            let n = n - 16;
            Color::Indexed(16 + (n / 36).saturating_sub(1) * 36 + (n / 6 % 6).saturating_sub(1) * 6 + (n % 6).saturating_sub(1))
        }
        _ => t.dim,
    }
}

fn ink(drawn: &str, a: Color, b: Color) -> impl Iterator<Item = Option<Color>> {
    drawn.bytes().map(move |c| match c {
        b'a' => Some(a),
        b'b' => Some(b),
        _ => None,
    })
}

fn pixel(up: Option<Color>, down: Option<Color>) -> Span<'static> {
    match (up, down) {
        (None, None) => Span::from(" "),
        (Some(a), None) => Span::from("▀").fg(a),
        (None, Some(b)) => Span::from("▄").fg(b),
        (Some(a), Some(b)) if a == b => Span::from(" ").bg(a),
        (Some(a), Some(b)) => Span::from("▀").fg(a).bg(b),
    }
}

fn bud(t: &Theme, half: usize) -> Vec<Span<'static>> {
    let row = |n: usize| ink(BUD[n], t.accent, stem(t));
    row(half * 2).zip(row(half * 2 + 1)).map(|(a, b)| pixel(a, b)).collect()
}

fn logo(t: &Theme) -> Vec<Line<'static>> {
    let row = |n: usize| ink(LOGO[n], t.accent, stem(t));
    let line = |n: usize| Line::from(row(n * 2).zip(row(n * 2 + 1)).map(|(a, b)| pixel(a, b)).collect::<Vec<_>>()).centered();
    (0..LOGO.len() / 2).map(line).collect()
}

fn letter(name: &str) -> String {
    name.chars().next().unwrap_or(' ').to_uppercase().to_string()
}

fn chip(first: &str, back: Color) -> Span<'static> {
    Span::from(format!(" {first}{}", " ".repeat(2usize.saturating_sub(first.width())))).fg(over(back)).bg(back).bold()
}

type Row = (Line<'static>, Vec<(usize, usize, String)>, Range<usize>);

fn rule(text: &str, fit: Fit, color: Color) -> Row {
    let text = format!("{}{text} ", " ".repeat(side(fit.width)));
    let line = "─".repeat((side(fit.width) + room(fit)).saturating_sub(text.width()));
    (Line::from(text + &line).fg(color), Vec::new(), 0..0)
}

fn paint<W: Write>(app: &App<W>, i: usize, fit: Fit) -> Vec<Row> {
    let width = fit.width;
    let (t, c) = (&look(app), &app.chats[app.at]);
    let l = &c.lines[i];
    let (name, shade) = if l.mine { ("you", t.accent) } else { (app.name(&l.who), color(t, &l.who)) };
    let pad = side(width);
    let (text, marks) = marks(l, &if c.group && !l.mine { app.mine(c) } else { Vec::new() });
    let urls: Vec<&Range<usize>> = marks.iter().filter(|m| m.1 == Kind::Link).map(|m| &m.0).collect();
    let held = held(app, i, text.len());
    let mut rows = Vec::new();
    if l.fresh {
        rows.push(rule(&l.day, fit, t.dim));
    }
    let same = same(c, i);
    if pad > 0 && i > 0 && !same && !fit.tight {
        rows.insert(0, (Line::default(), Vec::new(), 0..0));
    }
    let face = small(app, sender(app, l)).filter(|_| pad > 0 && !l.note && !same);
    if !l.note && (pad == 0 || !same) {
        let mut head = match pad {
            0 => Vec::new(),
            _ if let Some(p) = face => [half(p, 0), vec![" ".into()]].concat(),
            _ if app.option("letters") == "on" => vec![" ".into(), chip(&letter(name), shade), " ".into()],
            _ => vec!["  │  ".fg(shade)],
        };
        head.extend([Span::from(name.to_string()).fg(shade).bold(), format!("  {}", l.time).fg(t.dim)]);
        rows.push((Line::from(head), Vec::new(), 0..0));
    }
    for (n, r) in wrap(&text, room(fit)).into_iter().enumerate() {
        let mut spans = Vec::new();
        if pad > 0 && l.note {
            spans.push(Span::from(if n == 0 { "   · " } else { "     " }).fg(t.dim));
        } else if let Some(p) = face.filter(|_| n == 0) {
            spans.extend(half(p, 1));
            spans.push(" ".into());
        } else if pad > 0 {
            spans.push(Span::from("  │  ").fg(shade));
        }
        let mut cuts = vec![r.start, r.end];
        cuts.extend(marks.iter().flat_map(|m| [m.0.start, m.0.end]).filter(|c| r.contains(c)));
        cuts.extend([held.start, held.end].iter().filter(|c| r.contains(c) && text.is_char_boundary(**c)));
        cuts.sort();
        cuts.dedup();
        for part in cuts.windows(2) {
            let mut span = Span::from(text[part[0]..part[1]].to_string());
            if l.note {
                span = span.fg(t.dim).italic();
            }
            for (_, kind) in marks.iter().filter(|m| m.0.contains(&part[0])) {
                span = match kind {
                    Kind::Warn => span.fg(t.warn),
                    Kind::State | Kind::Quote => span.fg(t.dim),
                    Kind::Link => span.fg(t.accent).underlined(),
                    Kind::Code => span.bg(t.mark),
                    Kind::Bold => span.bold(),
                    Kind::Italic => span.italic(),
                    Kind::Struck => span.crossed_out(),
                    Kind::Me | Kind::Card => span.fg(t.accent).bold(),
                };
            }
            if held.contains(&part[0]) {
                span = span.fg(over(t.accent)).bg(t.accent);
            }
            spans.push(span);
        }
        let col = |at: usize| pad + text[r.start..at].width();
        let found = urls.iter().filter(|u| u.start < r.end && u.end > r.start);
        let url = |u: &Range<usize>| if l.link > 0 { format!("\x01{}", l.link) } else { text[u.clone()].to_string() };
        let found = found.map(|u| (col(u.start.max(r.start)), col(u.end.min(r.end)), url(u)));
        let found = found.collect();
        let mut line = Line::from(spans);
        let late = l.note || same && c.lines[i - 1].time != l.time;
        if pad > 0 && n == 0 && late {
            line.push_span(" ".repeat((pad + room(fit) + TIME).saturating_sub(line.width() + l.time.width())));
            line.push_span(l.time.clone().fg(t.dim));
        }
        if c.pick == Some(i) {
            let rest = width.saturating_sub(line.width());
            line.push_span(" ".repeat(rest));
            line = chosen(t, line);
        }
        rows.push((line, found, r));
    }
    if art(l, width) > 0 {
        rows.extend(l.art.iter().flat_map(|a| blocks(a, pad)).map(|b| (b, Vec::new(), 0..0)));
    }
    rows
}

const SPINE: border::Set = border::Set {
    top_left: "▌",
    bottom_left: "▌",
    vertical_left: "▌",
    top_right: " ",
    bottom_right: " ",
    vertical_right: " ",
    horizontal_top: " ",
    horizontal_bottom: " ",
};

fn frame(t: &Theme, title: String, on: bool) -> Block<'static> {
    let title = Span::from(if title.is_empty() { title } else { format!(" {title} ") }).fg(t.accent).bold();
    if t.rise != Color::Reset {
        return Block::bordered().border_set(SPINE).border_style(Style::new().fg(if on { t.accent } else { t.dim })).title(title).bg(t.rise);
    }
    Block::bordered().border_type(BorderType::Rounded).border_style(Style::new().fg(if on { t.accent } else { t.dim })).title(title)
}

fn wipe(f: &mut Frame, t: &Theme, area: Rect) {
    f.render_widget(Clear, area);
    let area = area.intersection(f.area());
    f.buffer_mut().set_style(area, Style::new().fg(t.text).bg(t.back));
}

fn over(back: Color) -> Color {
    let part = |n: u8| if n == 0 { 0 } else { 55 + 40 * n as usize };
    match back {
        Color::Indexed(n @ 16..232) => {
            let n = n - 16;
            let light = part(n / 36) * 30 + part(n / 6 % 6) * 59 + part(n % 6) * 11;
            Color::Indexed(if light < 14000 { 255 } else { 16 })
        }
        Color::Indexed(232..246) => Color::Indexed(255),
        _ => Color::Indexed(16),
    }
}

fn brighter(c: Color) -> Color {
    match c {
        Color::Indexed(n @ 16..232) => {
            let n = n - 16;
            Color::Indexed(16 + (n / 36 + 1).min(5) * 36 + (n / 6 % 6 + 1).min(5) * 6 + (n % 6 + 1).min(5))
        }
        Color::Indexed(232..246) => Color::Indexed(246),
        _ => Color::Indexed(15),
    }
}

fn deeper(c: Color) -> Color {
    match c {
        Color::Indexed(n @ 16..232) => {
            let n = n - 16;
            let deep = (n / 36).saturating_sub(1) * 36 + (n / 6 % 6).saturating_sub(1) * 6 + (n % 6).saturating_sub(1);
            if deep == 0 { c } else { Color::Indexed(16 + deep) }
        }
        Color::Indexed(n @ 234..) => Color::Indexed(n - 2),
        Color::Indexed(n @ 9..16) => Color::Indexed(n - 8),
        _ => c,
    }
}

fn hover<W: Write>(f: &mut Frame, app: &App<W>) {
    let t = &look(app);
    let hit = app.point.and_then(|p| app.buttons.iter().rfind(|b| b.0.contains(p)));
    let Some((spot, _)) = hit.filter(|_| app.sheet.as_ref().is_none_or(|s| !s.ask.is_empty())) else { return };
    let bright = [t.accent, t.warn, green(t)];
    let lift = |c: Color| match c {
        _ if c == t.mark => t.accent,
        _ if c == deeper(t.mark) => deeper(t.accent),
        _ if !bright.contains(&c) && bright.iter().any(|b| c == deeper(*b)) => bright.into_iter().find(|b| c == deeper(*b)).unwrap_or(c),
        _ if c == t.accent || c == t.warn || c == green(t) => brighter(c),
        _ => c,
    };
    for p in spot.positions() {
        let cell = &mut f.buffer_mut()[p];
        if matches!(cell.symbol(), "▀" | "▄") {
            cell.fg = lift(cell.fg);
        } else if lift(cell.bg) != cell.bg {
            cell.bg = lift(cell.bg);
            cell.fg = over(cell.bg);
        } else {
            cell.modifier |= Modifier::UNDERLINED;
        }
    }
}

fn chosen(t: &Theme, mut line: Line<'static>) -> Line<'static> {
    for s in line.spans.iter_mut().filter(|s| s.style.fg == Some(t.dim) && !s.content.starts_with(['▀', '▄', '█'])) {
        s.style.fg = Some(t.text);
    }
    line.bg(t.mark)
}

pub fn date(day: &str) -> String {
    day.split('.').rev().collect()
}

fn glance<W: Write>(app: &App<W>, c: &Chat) -> String {
    let Some(l) = c.lines.last() else { return String::new() };
    let who = match () {
        _ if l.note => String::new(),
        _ if l.mine => "you: ".into(),
        _ if c.group => format!("{}: ", app.name(&l.who)),
        _ => String::new(),
    };
    let text = l.text.split('\x0b').find(|t| !t.starts_with('>')).unwrap_or(&l.text);
    who + text.trim_start_matches("/me ")
}

fn list<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    let t = &look(app);
    f.buffer_mut().set_style(area, Style::new().bg(t.rise));
    if t.rise == Color::Reset {
        f.render_widget(frame(t, String::new(), false), area);
    }
    let mut inside = Block::bordered().inner(area);
    let width = inside.width as usize;
    let letters = app.option("letters") == "on";
    let most = if app.option("spacing") == "compact" { 2 } else { 3 };
    if !app.asking.is_empty() {
        let n = app.asking.len();
        let text = cut(&format!(" {n} request{}", if n == 1 { "" } else { "s" }), width).to_string();
        let asks = Rect { height: inside.height.min(1), ..inside };
        f.render_widget(Paragraph::new(text).fg(t.accent).bold(), asks);
        app.buttons.push((asks, "/requests".into()));
        let used = inside.height.min(most - 1);
        inside.y += used;
        inside.height -= used;
    }
    let high = (1..=most).rev().find(|n| (inside.height / n) as usize >= app.chats.len()).unwrap_or(1);
    let faces = high > 1 && app.chats.iter().any(|c| small(app, &c.name).is_some());
    let pad = match () {
        _ if faces => 7,
        _ if letters => 6,
        _ => 2,
    };
    let newest = app.chats.iter().filter_map(|c| c.lines.last()).map(|l| date(&l.day)).max().unwrap_or_default();
    let (mut lines, mut found) = (Vec::new(), Vec::new());
    let skip = (app.at + 1).saturating_sub((inside.height / high) as usize);
    for (i, c) in app.chats.iter().enumerate().skip(skip) {
        let on = i == app.at;
        let calls = app.call.as_ref().is_some_and(|v| v.who == c.name);
        let sign = if calls { "♪ " } else if c.pin > 0 { "^ " } else if c.group && !letters { "# " } else { "" };
        let named = c.called > 0 && (!c.muted || c.names);
        let count = if named { format!(" @ {} ", c.unread) } else if c.unread > 0 { format!(" {} ", c.unread) } else { String::new() };
        let quiet = c.muted && !named;
        let badge = Span::from(count.clone()).reversed().fg(if quiet { t.dim } else { t.accent });
        let number = if (1..10).contains(&i) { i.to_string() } else { " ".into() };
        let time = match c.lines.last() {
            Some(l) if high > 1 && (l.day.is_empty() || date(&l.day) == newest) => l.time.clone(),
            Some(l) if high > 1 => l.day.chars().take(5).collect(),
            _ => String::new(),
        };
        let end = if high > 1 { time.width() + 1 } else { count.len() };
        let name = cut(&format!("{sign}{}", app.name(&c.name)), width.saturating_sub(pad + 1 + end));
        let gap = " ".repeat(width.saturating_sub(pad + name.width() + end));
        let name = Span::from(format!("{name}{gap}"));
        let name = match () {
            _ if on || calls => name.fg(t.accent).bold(),
            _ if quiet => name.fg(t.dim),
            _ if c.unread > 0 => name.bold(),
            _ => name,
        };
        let back = |line| if on { chosen(t, line) } else { line };
        let face = small(app, &c.name).filter(|_| faces);
        let mark = |row: usize| match () {
            _ if let Some(p) = face => [vec![Span::from(if row == 0 { format!("{number} ") } else { "  ".into() }).fg(t.dim)], half(p, row), vec![" ".into()]].concat(),
            _ if !letters => vec![Span::from(format!("{:pad$}", if row == 0 { &number } else { "" })).fg(t.dim)],
            _ if i == 0 => [vec![Span::from(" ".repeat(pad - 5))], bud(t, row), vec![Span::from(" ")]].concat(),
            _ if row > 0 => vec![" ".repeat(pad).into()],
            _ => {
                let first = if c.group { "#".into() } else { letter(app.name(&c.name)) };
                vec![format!("{number} ").fg(t.dim), chip(&first, color(t, &c.name)), " ".repeat(pad - 5).into()]
            }
        };
        if face.is_some() {
            found.push((Rect { x: inside.x + 2, y: inside.y + lines.len() as u16, width: SMALL.0, height: SMALL.1 }, c.name.clone()));
        }
        let mut row = mark(0);
        row.push(name);
        if high == 1 {
            row.push(badge);
            lines.push(back(Line::from(row)));
            continue;
        }
        row.push(Span::from(format!("{time} ")).fg(t.dim));
        lines.push(back(Line::from(row)));
        let text = cut(&glance(app, c), width.saturating_sub(pad + 1 + count.len()));
        let gap = " ".repeat(width.saturating_sub(pad + text.width() + count.len()));
        let text = Span::from(format!("{text}{gap}"));
        let mut row = mark(1);
        row.extend([if c.unread > 0 && !quiet { text } else { text.fg(t.dim) }, badge]);
        lines.push(back(Line::from(row)));
        lines.extend((high > 2).then(Line::default));
    }
    let used = Rect { height: inside.height.min(lines.len() as u16), ..inside };
    f.render_widget(Paragraph::new(lines), inside);
    found.retain(|a| a.0.intersection(inside) == a.0);
    app.faces.extend(found);
    app.rows = (used, skip, high);
}

fn pill(f: &mut Frame, out: &mut Vec<(Rect, String)>, look: Style, spot: Rect, text: &str, line: &str) {
    let spot = spot.intersection(f.area());
    if spot.is_empty() {
        return;
    }
    let (back, under) = (look.bg.unwrap_or(Color::Reset), f.buffer_mut()[spot.as_position()].bg);
    let low = if deeper(back) == under { back } else { deeper(back) };
    let wide = spot.width as usize;
    let edge = "▀".repeat(wide);
    let rows = [
        Line::from(edge.clone()).fg(back).reversed(),
        Line::from(format!("{text:^wide$}")).style(look),
        Line::from(edge).fg(low),
    ];
    f.render_widget(Paragraph::new(rows.to_vec()), spot);
    out.push((spot, line.into()));
}

fn button(f: &mut Frame, out: &mut Vec<(Rect, String)>, look: Style, area: &mut Rect, text: &str, line: &str) {
    let text = format!(" {text} ");
    let wide = text.width() as u16;
    if wide > area.width {
        return;
    }
    let spot = Rect { width: wide, height: 1, ..*area };
    f.render_widget(Paragraph::new(text).style(look), spot);
    out.push((spot, line.into()));
    area.x += (wide + 1).min(area.width);
    area.width = area.width.saturating_sub(wide + 1);
}

fn wave(levels: &std::collections::VecDeque<u8>, width: usize, color: Color) -> [Vec<Span<'static>>; 2] {
    let some: Vec<usize> = levels.iter().skip(levels.len().saturating_sub(width)).map(|l| (*l as usize).div_ceil(2)).collect();
    [2, 0].map(|low| {
        let bar = |h: &usize| if low + h == 0 { "·".into() } else { pixel((*h > low + 1).then_some(color), (*h > low).then_some(color)) };
        std::iter::once(Span::from(" ".repeat(width - some.len()))).chain(some.iter().map(bar)).collect()
    })
}

fn calling<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect, panel: bool) {
    let Some(c) = app.call.as_ref().filter(|_| area.height > 2) else { return };
    let t = &look(app);
    let block = frame(t, "call".into(), true);
    let mut inside = block.inner(area);
    wipe(f, t, area);
    f.render_widget(block, area);
    let way = c.route.name();
    let time = format!("{}:{:02}", c.seconds / 60, c.seconds % 60);
    let (state, about) = match c.what.as_str() {
        "asking" => ("calls will reveal ip".fg(t.warn).bold(), "type /yes to agree, anything else stops"),
        "calling" => (format!("calling {way}").into(), "waiting for them to answer"),
        "connecting" => (format!("connecting {way}").into(), if c.route == Route::I2p { "this can take a minute" } else { "a few seconds" }),
        _ => (format!("{time}  {way}").into(), ""),
    };
    let mut all = vec![(if c.what == "asking" { "ctrl+x stop" } else { "ctrl+x hang up" }, "/hangup", fill(t.warn))];
    if c.what != "asking" {
        all.push((if c.mic { "ctrl+t microphone off" } else { "ctrl+t microphone on" }, "/mic", Style::new().bg(t.mark).fg(t.accent).bold()));
    }
    let mut out = std::mem::take(&mut app.buttons);
    let soft = Style::new().bg(t.mark).fg(t.accent).bold();
    let (text, line, look) = match app.share.as_str() {
        "" => ("show your screen", "/screen", soft),
        "offered" => ("look at their screen", "/watch", fill(t.accent)),
        "opening" => ("opening their screen, stop", "/watch", soft),
        "looking" => ("close their screen", "/watch", soft),
        "showing" => ("they see your screen, stop", "/screen", fill(t.warn)),
        _ => ("asking them to look, stop", "/screen", soft),
    };
    let text = match app.share.as_str() {
        _ if area.width as usize > text.width() + 12 => text,
        "" => "screen",
        "offered" => "look",
        _ => "stop screen",
    };
    let wide = text.width() as u16 + 2;
    let (keys, airy) = (matches!(inside.height, 3 | 5), inside.height > 4);
    let gap = 1 + airy as u16;
    let room = all.iter().map(|b| b.0.width() + 5).sum::<usize>() + text.width() + 5 + if keys { 75 } else { 0 };
    let mut edge = area.right().saturating_sub(2);
    if !panel && c.what == "talking" && inside.height > 2 && inside.width as usize > room {
        all.push((text, line, look));
    } else if !panel && c.what == "talking" && area.width > wide + 8 {
        edge -= wide;
        button(f, &mut out, look, &mut Rect { x: edge, y: area.y, width: wide, height: 1 }, text, line);
        edge -= 1;
    }
    let (voice, tint) = if c.voice { ("mute them", soft) } else { ("unmute them", fill(t.warn)) };
    let wide = voice.width() as u16 + if inside.height == 5 { 4 } else { 2 };
    if c.what == "talking" && inside.height == 1 && edge > area.x + wide + 7 {
        button(f, &mut out, tint, &mut Rect { x: edge - wide, y: area.y, width: wide, height: 1 }, voice, "/voice");
    }
    let name = cut(app.name(&c.who), 24);
    let mut first = vec![Span::from(format!(" {name}  ")).fg(t.accent).bold(), state];
    if c.what == "talking" && (inside.height > 1 || c.lost > 9) {
        first.push(match c.lost {
            0..=2 => "  good sound".fg(t.dim),
            3..=9 => format!("  {}% lost", c.lost).fg(t.dim),
            _ => format!("  bad connection, {}% lost", c.lost).fg(t.warn),
        });
    }
    let first = Line::from(first);
    if keys {
        let y = inside.y + airy as u16;
        for (text, line, look) in all {
            let wide = text.width() as u16 + 4;
            pill(f, &mut out, look, Rect { x: inside.right().saturating_sub(wide), y, width: wide, height: 3 }.intersection(inside), text, line);
            inside.width = inside.width.saturating_sub(wide + gap);
        }
    } else {
        let used = if inside.height == 1 { first.width() as u16 + 2 } else { 1 }.min(inside.width);
        let mut left = Rect { x: inside.x + used, y: inside.bottom() - 1, width: inside.width - used, height: 1 };
        for (text, line, look) in all {
            button(f, &mut out, look, &mut left, text, line);
            left.x += (gap - 1).min(left.width);
            left.width = left.width.saturating_sub(gap - 1);
        }
    }
    app.buttons = out;
    let Some(c) = &app.call else { return };
    f.render_widget(Paragraph::new(first), Rect { height: 1, ..inside });
    if inside.height == 1 {
        return;
    }
    let talking = c.what == "talking";
    let second = if talking {
        let half = (inside.width.saturating_sub(MUTE) as usize / 2).saturating_sub(3);
        let them = cut(&name, half / 2);
        let room = |label: &str| half.saturating_sub(label.width() + 2).min(WAVE);
        let mut mine = wave(&c.you, room("you"), t.accent);
        if !c.mic {
            mine = ["", "microphone off"].map(|s| vec![format!("{:1$}", s, room("you")).fg(t.warn)]);
        }
        let labels = [["", ""], ["you", &them]].map(|l| [format!(" {:3} ", l[0]), format!("   {:1$} ", l[1], them.width())]);
        let theirs = wave(&c.them, room(&them), if !c.voice || t.text == Color::Reset { t.dim } else { t.text });
        let row = |((l, a), b): ((&[String; 2], &Vec<Span<'static>>), &Vec<Span<'static>>)| {
            Line::from([vec![l[0].clone().fg(t.dim)], a.clone(), vec![l[1].clone().fg(t.dim)], b.clone()].concat())
        };
        labels.iter().zip(&mine).zip(&theirs).map(row).collect::<Vec<Line>>()
    } else {
        vec![Line::from(format!(" {about}")).fg(t.dim)]
    };
    let used = second.iter().map(Line::width).max().unwrap_or(0) as u16 + 3;
    let y = inside.y + 1 + airy as u16;
    f.render_widget(Paragraph::new(second), Rect { y, height: 2, ..inside });
    if !talking || used + wide > inside.width {
        return;
    }
    let spot = Rect { x: inside.x + used, y: y + 1, width: wide, height: 1 };
    if inside.height == 5 {
        pill(f, &mut app.buttons, tint, Rect { y: y - 1, height: 3, ..spot }, voice, "/voice");
    } else {
        button(f, &mut app.buttons, tint, &mut spot.clone(), voice, "/voice");
    }
}

fn recording<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    let Some(r) = app.record.as_ref().filter(|_| area.height > 2) else { return };
    let t = &look(app);
    let title = if area.width < 62 { "ctrl+r send, ctrl+x drop" } else { "voice message" };
    let block = frame(t, title.into(), true);
    let mut inside = block.inner(area);
    wipe(f, t, area);
    f.render_widget(block, area);
    let time = format!("{}:{:02}", r.seconds / 60, r.seconds % 60);
    let about = match r.state.as_str() {
        "starting" => "opening the microphone",
        "kept" => "not sent yet",
        _ => "recording",
    };
    let name = cut(app.name(&r.who), 24);
    let first = Line::from(vec![Span::from(format!(" to {name}  ")).fg(t.accent).bold(), time.into(), format!("  {about}").fg(t.dim)]);
    let all = [("throw away", "/record off", "ctrl+x", fill(t.warn)), ("send", "/record", "ctrl+r", fill(t.accent))];
    if inside.height > 2 {
        let mut right = inside;
        for (text, line, key, look) in all {
            let text = format!("{key} {text}");
            let wide = text.width() as u16 + 4;
            pill(f, &mut app.buttons, look, Rect { x: right.right().saturating_sub(wide), width: wide, height: 3, ..right }, &text, line);
            right.width = right.width.saturating_sub(wide + 2);
        }
        inside.width = right.width;
        let rows = wave(&r.wave, (inside.width as usize).saturating_sub(2).min(WAVE), t.accent).map(|w| Line::from([vec![" ".into()], w].concat()));
        f.render_widget(Paragraph::new(rows.to_vec()), Rect { y: inside.y + 1, height: 2, ..inside });
    } else {
        let used = (first.width() as u16 + 2).min(inside.width);
        let mut left = Rect { x: inside.x + used, width: inside.width - used, height: 1, ..inside };
        for (text, line, _, look) in all.into_iter().rev() {
            button(f, &mut app.buttons, look, &mut left, text, line);
        }
    }
    f.render_widget(Paragraph::new(first), Rect { height: 1, ..inside });
}

fn streaming<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    if area.height < 3 {
        return;
    }
    let t = &look(app);
    let s = &app.stream;
    let mine = app.share == "showing";
    let block = frame(t, if mine { "your screen" } else { "their screen" }.into(), true);
    let inside = block.inner(area);
    wipe(f, t, area);
    f.render_widget(block, area);
    let mut out = std::mem::take(&mut app.buttons);
    let soft = Style::new().bg(t.mark).fg(t.accent).bold();
    let row = |y: u16| Rect { x: inside.x + 1, y: inside.y + y, width: inside.width.saturating_sub(2), height: 1 }.intersection(inside);
    let (text, line) = if mine { ("stop", "/screen") } else { ("close", "/watch") };
    let end = text.width() as u16 + 2;
    let mut first = row(0);
    let right = Rect { x: first.right().saturating_sub(end), width: end.min(first.width), ..first };
    button(f, &mut out, if mine { fill(t.warn) } else { soft }, &mut right.clone(), text, line);
    first.width = first.width.saturating_sub(end + 1);
    let speed = match s.much {
        0..=999 => format!("{} kbit/s", s.much),
        n => format!("{}.{} mbit/s", n / 1000, n % 1000 / 100),
    };
    let whole = if mine { s.what.as_str() } else { app.name(app.call.as_ref().map_or("", |c| &c.who)) };
    let least = whole.width().min(12) + 3;
    let mut numbers = if s.high == 0 { "just started".into() } else { format!("{}p   {} a second", s.high, s.rate) };
    if s.high > 0 && numbers.width() + speed.width() + 3 + least <= first.width as usize {
        numbers = format!("{numbers}   {speed}");
    }
    let about = cut(whole, (first.width as usize).saturating_sub(numbers.width() + 3).min(40)).to_string();
    let head = vec![Span::from(about).fg(t.accent).bold(), "   ".into(), Span::from(numbers).fg(t.dim)];
    f.render_widget(Paragraph::new(Line::from(head)), first);
    let label = |f: &mut Frame, area: &mut Rect, text: &str, look: Style| {
        let wide = (text.width() as u16).min(area.width);
        f.render_widget(Paragraph::new(text.to_string()).style(look), Rect { width: wide, ..*area });
        area.x += wide;
        area.width -= wide;
    };
    let dim = Style::new().fg(t.dim);
    let wide = inside.width >= 78;
    let gap = 1 + (inside.height > 2 + !wide as u16) as u16;
    let mut left = row(gap);
    label(f, &mut left, "picture  ", dim);
    for (i, (name, _)) in QUALITY.iter().enumerate() {
        button(f, &mut out, if i == s.kind { fill(t.accent) } else { soft }, &mut left, name, &format!("/stream {name}"));
    }
    if wide {
        label(f, &mut left, "    ", dim);
    } else {
        left = row(2 * gap);
    }
    label(f, &mut left, "sound  ", dim);
    match (s.sound, mine) {
        (0, _) => label(f, &mut left, "none", dim),
        (on, true) => {
            button(f, &mut out, if on == 1 { fill(t.accent) } else { soft }, &mut left, if on == 1 { "on" } else { "off" }, "/stream mute");
            let text = cut(&s.hear, left.width as usize).to_string();
            label(f, &mut left, &text, dim);
        }
        (on, false) => {
            button(f, &mut out, soft, &mut left, "-", "/stream quieter");
            let long = BAR.min((left.width as usize).saturating_sub(18));
            let at = (s.loud * long).div_ceil(100).max(1) - 1;
            for i in 0..long {
                let spot = Rect { x: left.x + i as u16, width: 1, ..left };
                let color = if on == 1 && i <= at { t.accent } else { t.dim };
                let sign = if i == at { Span::from(" ").bg(color) } else { Span::from("─").fg(color) };
                f.render_widget(Paragraph::new(sign), spot);
                out.push((spot, format!("/stream {}", (i + 1) * 100 / long)));
            }
            left.x += long as u16 + 1;
            left.width = left.width.saturating_sub(long as u16 + 1);
            button(f, &mut out, soft, &mut left, "+", "/stream louder");
            label(f, &mut left, &format!("{:<5}", format!("{}%", s.loud)), dim);
            button(f, &mut out, if on == 1 { soft } else { fill(t.warn) }, &mut left, if on == 1 { "mute" } else { "muted" }, "/stream mute");
        }
    }
    app.buttons = out;
}

fn middle(area: Rect, width: u16, height: u16) -> Rect {
    let (width, height) = (width.min(area.width), height.min(area.height));
    Rect { x: area.x + (area.width - width) / 2, y: area.y + (area.height - height) / 2, width, height }
}

fn cover<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    wipe(f, &look(app), area);
    app.spot = app.spot.filter(|s| !s.intersects(area));
    app.arts.retain(|a| !a.0.intersects(area));
    app.faces.retain(|a| !a.0.intersects(area));
    app.links.retain(|l| !l.0.intersects(area));
    app.buttons.retain(|b| !b.0.intersects(area));
}

fn ringing<W: Write>(f: &mut Frame, app: &mut App<W>, all: Rect) {
    if !app.ringing() {
        return;
    }
    let tall = all.height > 14;
    let area = middle(all, 52, if tall { 11 } else { 8 });
    cover(f, app, area);
    let t = &look(app);
    let Some(c) = &app.call else { return };
    let block = frame(t, "incoming call".into(), true);
    let mut inside = block.inner(area);
    f.render_widget(block, area);
    inside = Rect { x: inside.x + 1, y: inside.y + tall as u16, width: inside.width.saturating_sub(2), height: inside.height.saturating_sub(tall as u16) };
    let mut last = Rect { y: inside.bottom().saturating_sub(1), height: inside.height.min(1), ..inside };
    let half = Rect { y: inside.bottom().saturating_sub(3), width: inside.width.saturating_sub(1) / 2, height: 3, ..inside };
    let spot = Rect { width: PICTURE.0, height: PICTURE.1, ..inside };
    if inside.height > PICTURE.1 && inside.width > PICTURE.0 + 20 && face(f, app, &c.who, spot) {
        app.ring = sharp(app, &c.who).then_some(spot);
        inside.x += PICTURE.0 + 2;
        inside.width -= PICTURE.0 + 2;
    }
    let width = inside.width as usize;
    let lines = vec![
        Line::from(vec![Span::from(cut(app.name(&c.who), width.saturating_sub(11))).fg(t.accent).bold(), " is calling".bold()]),
        Line::from(cut(&c.who, width)).fg(t.dim),
        Line::from(c.route.name()),
        match c.route {
            Route::Direct => Line::from("calls will reveal ip").fg(t.warn),
            Route::I2p => Line::from("your ip address stays hidden").fg(t.dim),
            Route::Relay => Line::from("your ip address stays hidden from them").fg(t.dim),
            Route::Open => Line::from(""),
        },
    ];
    f.render_widget(Paragraph::new(lines), Rect { height: inside.height.saturating_sub(1).min(4), ..inside });
    let all = [("ctrl+y accept", "/answer", fill(green(t))), ("ctrl+x decline", "/hangup", fill(t.warn))];
    for (i, (text, line, look)) in all.into_iter().enumerate() {
        match tall {
            true => pill(f, &mut app.buttons, look, Rect { x: half.x + i as u16 * (half.width + 1), ..half }, text, line),
            false => button(f, &mut app.buttons, look, &mut last, text, line),
        }
    }
}

fn sheet<W: Write>(f: &mut Frame, app: &mut App<W>, all: Rect) {
    let Some(s) = &app.sheet else { return };
    let long = |pick: fn(&Item) -> &str| s.list.iter().map(|e| pick(e).width()).max().unwrap_or(0);
    let (names, ask) = (long(|e| &e.0), !s.ask.is_empty());
    let area = match ask {
        true => middle(all, (s.ask.width().max(s.about.lines().map(|l| l.width()).max().unwrap_or(0)) + 7).clamp(54, 76) as u16, 9 + s.about.lines().count() as u16),
        false => middle(all, (names + long(|e| &e.1) + 9).clamp(40, 76) as u16, s.list.len() as u16 + 4),
    };
    cover(f, app, area);
    let (t, Some(s)) = (&look(app), &app.sheet) else { return };
    let hint = if ask { " left, right, enter, esc to close " } else { " up, down, enter, esc to close " };
    let block = frame(t, cut(&s.title, area.width.saturating_sub(4) as usize), true).title_bottom(Line::from(hint).fg(t.dim));
    let mut inside = block.inner(area);
    f.render_widget(block, area);
    app.buttons.clear();
    if inside.height > 2 && inside.width > 4 {
        inside = Rect { x: inside.x + 1, y: inside.y + 1, width: inside.width - 2, height: inside.height - 2 };
    }
    let width = inside.width as usize;
    if ask {
        let text = Line::from(cut(&s.ask, width.saturating_sub(1)));
        let about = s.about.lines().map(|l| Line::from(cut(l, width.saturating_sub(1))).fg(t.dim));
        f.render_widget(Paragraph::new(std::iter::once(text.bold()).chain(about).collect::<Vec<_>>()), Rect { x: inside.x + 1, width: inside.width.saturating_sub(1), ..inside });
        let mut row = Rect { x: inside.x + 1, y: inside.bottom().saturating_sub(1), width: inside.width.saturating_sub(1), height: inside.height.min(1) };
        for (i, (name, _, line)) in s.list.iter().enumerate() {
            let back = if risky(line) { t.warn } else { t.accent };
            let look = if i == s.at { Style::new().bg(back).fg(over(back)).bold() } else { Style::new().bg(t.mark).fg(if risky(line) { t.warn } else { t.text }) };
            let wide = name.width() as u16 + 6;
            if inside.height as usize > s.about.lines().count() + 4 && wide <= row.width {
                pill(f, &mut app.buttons, look, Rect { y: row.y - 2, width: wide, height: 3, ..row }, name, line);
                row = Rect { x: row.x + (wide + 1).min(row.width), width: row.width.saturating_sub(wide + 1), ..row };
            } else {
                button(f, &mut app.buttons, look, &mut row, &format!(" {name} "), line);
            }
        }
        return;
    }
    let skip = (s.at + 1).saturating_sub(inside.height as usize);
    for (n, (i, (name, about, line))) in s.list.iter().enumerate().skip(skip).take(inside.height as usize).enumerate() {
        let row = Rect { y: inside.y + n as u16, height: 1, ..inside };
        let about = cut(about, width.saturating_sub(names + 5));
        let first = Span::from(format!(" {name}{}", " ".repeat(names + 3 - name.width())));
        let look = if risky(line) { t.warn } else { t.accent };
        let show = Line::from(vec![if i == s.at { first.fg(look).bold() } else if risky(line) { first.fg(look) } else { first }, Span::from(about).fg(t.dim)]);
        let back = if i == s.at { Style::new().bg(t.mark) } else { Style::new() };
        f.render_widget(Paragraph::new(if i == s.at { chosen(t, show) } else { show }).style(back), row);
        app.buttons.push((row, line.clone()));
    }
}

fn risky(line: &str) -> bool {
    matches!(line.trim_end(), "/delete" | "/unsend" | "/leave" | "/clear" | "unsend")
}

fn header<W: Write>(f: &mut Frame, app: &App<W>, area: Rect, who: &str, name: &str, state: Vec<Span>, lit: bool) -> Option<Rect> {
    let t = &look(app);
    let spot = Rect { width: PICTURE.0, height: PICTURE.1, ..area };
    let used = if face(f, app, who, spot) { PICTURE.0 + 2 } else { 1 };
    let text = Rect { x: area.x + used, width: area.width.saturating_sub(used), height: 3, ..area };
    let lines = vec![name.to_string().fg(if lit { t.accent } else { t.text }).bold().into(), who.to_string().fg(t.dim).into(), Line::from(state)];
    f.render_widget(Paragraph::new(lines), text);
    sharp(app, who).then_some(spot)
}

fn sharp<W: Write>(app: &App<W>, who: &str) -> bool {
    app.option("pictures") == "on" && app.pictures.contains_key(who) && app.sharp()
}

fn face<W: Write>(f: &mut Frame, app: &App<W>, who: &str, spot: Rect) -> bool {
    let raw = app.pictures.get(who).filter(|_| app.option("pictures") == "on");
    if let Some(p) = raw.and_then(|p| RgbImage::from_raw(picture::SHOWN, picture::SHOWN, p.clone())) {
        f.render_widget(Paragraph::new(blocks(&picture::fit(&p, spot.width as u32, spot.height as u32 * 2), 0)), spot);
        return true;
    }
    if app.option("letters") == "off" {
        return false;
    }
    let group = app.chats.iter().any(|c| c.group && c.name == who);
    let (first, back) = (if group { "#".into() } else { letter(app.name(who)) }, color(&look(app), who));
    let rows = vec![Line::default(), Line::from(first).bold().centered()];
    f.render_widget(Paragraph::new(rows).fg(over(back)).bg(back), spot);
    true
}

fn talk<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect, lit: bool) {
    let t = &look(app);
    let mut inside = Block::bordered().inner(area);
    app.spot = None;
    let tall = app.at > 0 && inside.height >= 14 && inside.width >= 30;
    if tall {
        let c = &app.chats[app.at];
        let what = match () {
            _ if app.blocked.contains(&c.name) => "blocked, /unblock".fg(t.warn),
            _ if c.public => "public, not encrypted, anybody can read it".fg(t.warn).bold(),
            _ if c.group => "private group".fg(t.dim),
            _ if app.bare.get(&c.name) == Some(&'2') => "not encrypted".fg(t.warn).bold(),
            _ if app.bare.get(&c.name) == Some(&'3') => "their keys are gone".fg(t.warn),
            _ if app.bare.get(&c.name) == Some(&'4') => "their new keys are gone".fg(t.warn),
            _ if app.bare.contains_key(&c.name) => "their app can't encrypt".fg(t.warn),
            _ if app.known.contains(&c.name) => "verified".fg(t.dim),
            _ => "not verified, /verify".fg(t.warn),
        };
        let mut state = vec![what];
        if !c.group && app.listed.get(&c.name) == Some(&false) {
            state.push(", didn't accept you yet".fg(t.dim));
        }
        if c.muted {
            state.push(if c.names { ", muted, except your name" } else { ", muted" }.fg(t.dim));
        }
        if let Some(time) = app.timers.get(&c.name).filter(|s| !s.is_empty()) {
            state.push(format!(", messages disappear after {time}").fg(t.dim));
        }
        let long = state.iter().map(|s| s.width()).sum::<usize>();
        let used = app.name(&c.name).width().max(c.name.width()).max(long) as u16 + PICTURE.0 + 4;
        app.spot = header(f, app, inside, &c.name, app.name(&c.name), state, lit);
        let mut all = vec![("≡ menu", "/menu", Style::new().bg(t.mark).fg(t.accent).bold())];
        if !c.group && app.bare.contains_key(&c.name) && !app.blocked.contains(&c.name) {
            match app.bare.get(&c.name) {
                Some('2') => {}
                Some('4') => all.push(("use older", "/older", fill(t.warn))),
                _ => all.push(("write anyway", "/plain", fill(t.warn))),
            }
        } else if !c.group && !app.known.contains(&c.name) && !app.blocked.contains(&c.name) {
            all.push(("verify", "/verify", fill(t.warn)));
        } else if !c.group && app.call.is_none() {
            all.push(("♪ call", "/call", fill(t.accent)));
        }
        let (mut end, from) = (inside.right(), inside.x + used);
        for (text, line, look) in all {
            let wide = text.width() as u16 + 4;
            if end < from + wide {
                break;
            }
            pill(f, &mut app.buttons, look, Rect { x: end - wide, width: wide, height: 3, ..inside }, text, line);
            end -= wide + 1;
        }
        inside.y += PICTURE.1 + 1;
        inside.height -= PICTURE.1 + 1;
        let c = &app.chats[app.at];
        let all = c.lines.iter().filter(|l| l.pinned).count();
        if let Some(l) = c.lines.iter().rfind(|l| l.pinned) {
            let who = if l.mine { "you" } else { app.name(&l.who) };
            let more = if all > 1 { format!("  +{}", all - 1) } else { String::new() };
            let room = (inside.width as usize).saturating_sub(8 + who.width() + 2 + more.width() + 1);
            let row = Rect { height: 1, ..inside };
            let text = cut(&l.text.replace('\x0b', " "), room);
            let line = vec![" pinned ".fg(t.accent).bold(), format!("{who}: ").fg(t.dim), text.into(), more.fg(t.dim)];
            f.render_widget(Paragraph::new(Line::from(line)), row);
            app.buttons.push((row, if all > 1 { "/pins".into() } else { format!("hit! {}\t{}", c.name, l.id) }));
            inside.y += 2;
            inside.height -= 2;
        }
    }
    let (width, high) = (inside.width as usize, inside.height as usize);
    let fit = Fit { width, read: size(app.option("text"), READ), tight: app.option("spacing") == "compact" };
    app.size = (fit, high);
    let c = &mut app.chats[app.at];
    c.scroll = c.scroll.min(total(c, fit).saturating_sub(high));
    let c = &app.chats[app.at];
    let title = match app.names.get(&c.name) {
        Some(n) => format!("{n}, {}", c.name),
        _ => c.name.clone(),
    };
    let mut block = if t.rise == Color::Reset { frame(t, String::new(), false) } else { Block::new() };
    if !tall && app.at > 0 {
        let open = c.public || app.bare.get(&c.name) == Some(&'2');
        let title = if open { format!("not encrypted: {title}") } else { title };
        let shade = if open { t.warn } else if lit { t.accent } else { t.dim };
        block = block.title(Line::from(format!(" {} ", cut(&title, area.width.saturating_sub(4) as usize))).fg(shade).bold());
    }
    let (mut rows, mut seen, mut arts, mut faces) = (Vec::new(), Vec::new(), Vec::new(), Vec::new());
    let need = c.scroll + high;
    for i in (0..c.lines.len()).rev() {
        let (l, deep) = (&c.lines[i], art(&c.lines[i], width));
        if l.fine.is_some() && deep > 0 && rows.len() >= c.scroll && rows.len() + deep <= need {
            let up = (rows.len() + deep - c.scroll) as u16;
            let wide = l.art.as_ref().map_or(0, |a| a.width() as u16);
            arts.push((Rect { x: inside.x + side(width) as u16, y: inside.bottom() - up, width: wide, height: deep as u16 }, l.link));
        }
        let before = rows.len();
        rows.extend(paint(app, i, fit).into_iter().rev());
        let who = sender(app, l);
        if side(width) > 0 && !l.note && !same(c, i) && small(app, who).is_some() {
            let up = rows.len() - l.fresh as usize - (i > 0 && !fit.tight) as usize;
            if up <= need && up >= c.scroll + SMALL.1 as usize && up >= before + SMALL.1 as usize {
                let y = inside.bottom() - (up - c.scroll) as u16;
                faces.push((Rect { x: inside.x, y, width: SMALL.0, height: SMALL.1 }, who.to_string()));
            }
        }
        seen.extend(rows[seen.len()..].iter().map(|r| (i, r.2.clone())));
        if c.mark == Some(i) {
            rows.push(rule("new", fit, t.accent));
            seen.push((i, 0..0));
        }
        if rows.len() >= need {
            break;
        }
    }
    let from = c.scroll;
    let rows: Vec<Row> = rows.into_iter().skip(from).take(high).collect();
    if c.scroll > 0 {
        block = block.title_bottom(Line::from(format!(" {} more below ", c.scroll)).fg(t.accent).right_aligned());
    }
    f.render_widget(block, area);
    let mut links = Vec::new();
    for (n, (line, found, _)) in rows.into_iter().enumerate() {
        let row = Rect { y: inside.bottom() - 1 - n as u16, height: 1, ..inside };
        for (from, to, url) in found {
            links.push((Rect { x: row.x + from as u16, width: (to - from) as u16, ..row }, url));
        }
        f.render_widget(Paragraph::new(line), row);
    }
    if tall && c.lines.is_empty() && c.name != HOME {
        let hint = Rect { height: 1, ..inside };
        f.render_widget(Paragraph::new("nothing here yet").fg(t.dim).centered(), hint);
    }
    let wide = inside.width.saturating_sub(2).max(1) as usize;
    let new = format!("your address is {}, your friends need it to write to you", app.me);
    let how = [
        "1  start a chat with the address of a friend, like name@server",
        "2  verify each other: read each other six words, in person or on the phone. until then their server could be reading along",
        "3  write, call and send files. ctrl+o shows what you can do, everywhere",
    ];
    let new: Vec<Line> = wrap(&new, wide).into_iter().map(|r| new[r].to_string().into()).collect();
    let part = |s: &'static str| wrap(&s[3..], wide.saturating_sub(3).max(1)).into_iter().enumerate().map(move |(i, r)| Line::from(format!("{}{}", if i == 0 { &s[..3] } else { "   " }, &s[3..][r])));
    let how: Vec<Line> = how.into_iter().flat_map(part).collect();
    let need = (new.len() + how.len()) as u16 + 7;
    let steps = app.at == 0 && app.chats.len() == 1 && inside.height > need;
    let deep = LOGO.len() as u16 / 2;
    if app.at == 0 && total(c, fit) + deep as usize + 2 + if steps { need as usize } else { 0 } <= high {
        let top = if steps { 1 } else { (inside.height - deep) / 3 };
        f.render_widget(Paragraph::new(logo(t)), Rect { y: inside.y + top, height: deep, ..inside });
        inside.y += if steps { deep + 2 } else { 0 };
    }
    if steps {
        let room = Rect { x: inside.x + 1, y: inside.y + 1, width: wide as u16, height: need - 1 };
        wipe(f, t, room);
        let top = new.len() as u16 + 2;
        f.render_widget(Paragraph::new([vec!["welcome to clove".fg(t.accent).bold().into(), Line::default()], new].concat()), room);
        let mut x = room.x;
        for (text, line, look) in [("+ start a chat", "/open ", fill(t.accent)), ("copy my address", "/address", Style::new().bg(t.mark).fg(t.accent).bold())] {
            let spot = Rect { x, y: room.y + top, width: text.width() as u16 + 4, height: 3 }.intersection(room);
            pill(f, &mut app.buttons, look, spot, text, line);
            x = (spot.right() + 1).min(room.right());
        }
        f.render_widget(Paragraph::new(how), Rect { y: room.y + top + 4, height: room.height - top - 4, ..room });
    }
    app.links = links;
    app.arts.extend(arts);
    app.faces.extend(faces);
    app.seen = (inside, seen.into_iter().skip(from).collect());
}

fn flow(text: &[char], cursor: usize, width: usize) -> (Vec<String>, usize, usize) {
    let (mut rows, mut used, mut at) = (vec![String::new()], 0, (0, 0));
    for (i, c) in text.iter().chain([&' ']).enumerate() {
        let w = c.width().unwrap_or(0);
        if used + w > width {
            rows.push(String::new());
            used = 0;
        }
        if i == cursor {
            at = (rows.len() - 1, used);
        }
        if *c == '\n' {
            rows.push(String::new());
            used = 0;
        } else if i < text.len() {
            rows.last_mut().unwrap().push(*c);
            used += w;
        }
    }
    (rows, at.0, at.1)
}

fn typing<W: Write>(f: &mut Frame, app: &App<W>, area: Rect, rows: Vec<String>, row: usize, x: usize) {
    let title = match app.mode {
        _ if app.page.as_ref().is_some_and(|p| p.typing.is_some()) => "enter saves, esc keeps the old one".into(),
        _ if app.edit.is_some() => "changing your message, esc to stop".into(),
        Mode::Insert if app.chats[app.at].public => format!("not encrypted, anybody can read it, to {}", app.name(&app.chats[app.at].name)),
        Mode::Insert if app.bare.get(&app.chats[app.at].name) == Some(&'2') => format!("not encrypted, to {}", app.name(&app.chats[app.at].name)),
        Mode::Insert if app.at > 0 => format!("to {}", app.name(&app.chats[app.at].name)),
        Mode::Insert => "start a chat".into(),
        Mode::Normal => "normal, i to type".into(),
        Mode::Find => "search".into(),
        Mode::Jump => "go to chat".into(),
    };
    let block = frame(&look(app), cut(&title, area.width.saturating_sub(4) as usize), app.mode != Mode::Normal);
    let mut inside = block.inner(area);
    f.render_widget(block, area);
    (inside.x, inside.width) = (inside.x + 1, inside.width.saturating_sub(2));
    let skip = (row + 1).saturating_sub(inside.height as usize);
    let empty = app.mode == Mode::Insert && app.input.is_empty() && app.page.is_none();
    let hint = if app.at > 0 { "write a message, or / for commands" } else { "the address of a friend, or / for commands" };
    let hint = hint.fg(THEMES[app.theme].dim);
    let rows: Vec<Line> = if empty { vec![hint.into()] } else { rows.into_iter().skip(skip).map(Line::from).collect() };
    f.render_widget(Paragraph::new(rows), inside);
    if app.mode != Mode::Normal && app.keys.is_none() && app.view.is_none() && app.page.as_ref().is_none_or(|p| p.typing.is_some()) && !inside.is_empty() {
        f.set_cursor_position(Position::new(inside.x + x as u16, inside.y + (row - skip) as u16));
    }
}

fn menu<W: Write>(f: &mut Frame, app: &mut App<W>, above: Rect) {
    let all = app.menu();
    let high = (all.len() as u16 + 2).min(10).min(above.height);
    if all.is_empty() || high < 3 {
        return;
    }
    let t = &look(app);
    let area = Rect { y: above.bottom() - high, height: high, ..above };
    let at = app.pick.min(all.len() - 1);
    let skip = (at + 3).saturating_sub(high as usize);
    let width = area.width.saturating_sub(2) as usize;
    let show = |(i, (name, what)): (usize, &(String, String))| {
        let what = cut(what, width.saturating_sub(17));
        let name = cut(name, 14);
        let gap = " ".repeat(14 - name.width());
        let line = Line::from(vec![Span::from(format!(" {name}{gap} ")), Span::from(what).fg(t.dim)]);
        if i == at { line.fg(t.accent).bold() } else { line }
    };
    let lines: Vec<Line> = all.iter().enumerate().skip(skip).map(show).collect();
    let title = if app.mode == Mode::Jump { "up, down, enter" } else { "up, down, tab" };
    cover(f, app, area);
    f.render_widget(Paragraph::new(lines).block(frame(t, title.into(), false)), area);
}

fn devices<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    let Some(keys) = &app.keys else { return };
    let t = &look(app);
    let spoken = |k: &Key| !k.old && !keys.letters;
    let (mut lines, mut top, mut end, mut spots) = (Vec::new(), 0, 0, Vec::new());
    for (i, k) in keys.list.iter().enumerate() {
        spots.push(lines.len());
        let on = i == keys.at;
        top = if on { lines.len() } else { top };
        let kind = if k.old { ", not post-quantum" } else { "" };
        let head = format!("{} {}, {}{kind}", if on { '>' } else { ' ' }, if k.who == app.me { "you" } else { app.name(&k.who) }, k.state);
        let head = Line::from(head);
        lines.push(if on { head.fg(t.accent).bold() } else if k.state == "not verified" { head.fg(t.warn) } else { head });
        let print: Vec<char> = k.print.chars().collect();
        let groups = print.chunks(8).map(|c| c.iter().collect::<String>());
        let groups: Vec<String> = groups.map(|g| words::say(&g).filter(|_| spoken(k)).unwrap_or(g)).collect();
        let wide = if spoken(k) { 26 } else { 8 };
        let across = (area.width as usize / (wide + 5)).clamp(1, if spoken(k) { 3 } else { 4 });
        let asked = |n: usize| on && keys.ask.as_ref().is_some_and(|a| a.groups.contains(&n));
        for (r, row) in groups.chunks(across).enumerate() {
            let mut line = Line::from("  ");
            for (c, g) in row.iter().enumerate() {
                let n = r * across + c;
                line.push_span(Span::from(format!(" {:>2}", n + 1)).fg(t.dim));
                line.push_span(if asked(n) { Span::from(format!(" {} ", "·".repeat(wide))).fg(t.warn) } else { Span::from(format!(" {g:<wide$} ")) });
            }
            lines.push(line);
        }
        lines.push(Line::default());
        end = if on { lines.len() - 1 } else { end };
    }
    if lines.is_empty() {
        lines.push(Line::from(" looking up their devices").fg(t.dim));
    } else if keys.who != app.me && keys.list.iter().all(|k| k.who == app.me) {
        let text = "none of their devices is known yet. they show up here once you are connected, if they have used clove or another app with omemo";
        lines.extend(wrap(text, area.width.saturating_sub(5).max(1) as usize).into_iter().map(|r| Line::from(format!("  {}", &text[r])).fg(t.warn)));
    }
    let tab = if keys.letters { "words" } else { "letters" };
    let hint = match keys.list.get(keys.at).map(|k| k.state.as_str()) {
        Some("not verified") => format!(" enter or a click to verify it, tab for {tab}, esc to close "),
        Some("verified") => format!(" enter to stop trusting it, tab for {tab}, esc to close "),
        _ => format!(" up and down to choose, tab for {tab}, esc to close "),
    };
    let block = frame(t, format!("devices of {}", app.name(&keys.who)), true);
    let block = block.title_bottom(Line::from(hint).fg(t.dim));
    let high = area.height.saturating_sub(2) as usize;
    let skip = end.saturating_sub(high).min(top);
    wipe(f, t, area);
    f.render_widget(Paragraph::new(lines.split_off(skip)).block(block), area);
    let first = area.y + 1;
    if keys.ask.is_none() {
        let seen = spots.into_iter().enumerate().filter(|s| s.1 >= skip && s.1 - skip < high);
        app.buttons = seen.map(|(i, n)| (Rect { x: area.x + 1, y: first + (n - skip) as u16, width: area.width.saturating_sub(2), height: 1 }, format!("device {i}"))).collect();
    }
    let (Some(ask), Some(k)) = (&keys.ask, keys.list.get(keys.at)) else { return };
    let (a, b) = (ask.groups[0] + 1, ask.groups[1] + 1);
    let what = if spoken(k) { "the words at" } else { "group" };
    let text = match k.who == app.me {
        true => format!("look at the screen of that device, under \"your devices\", and type {what} {a} and {b} of what it shows there"),
        false => format!("the server could show you a false device, only {} can tell. ask them to type /verify too and read you {what} {a} and {b}, under \"you, this device{}\", in person or on the phone, not in this chat", app.name(&k.who), if k.old { ", not post-quantum" } else { "" }),
    };
    let wide = area.width.min(64);
    let rows = wrap(&text, wide.saturating_sub(6).max(1) as usize);
    let spot = middle(area, wide, rows.len() as u16 + 9);
    let block = frame(t, "is this really their device?".into(), true).title_bottom(Line::from(" enter checks it, esc to close ").fg(t.dim));
    let inside = block.inner(spot);
    wipe(f, t, spot);
    f.render_widget(block, spot);
    let mut lines = vec![Line::default()];
    lines.extend(rows.into_iter().map(|r| Line::from(format!("  {}", &text[r]))));
    lines.push(Line::default());
    for (n, part) in [a, b].into_iter().zip(words::halves(&ask.typed)) {
        lines.push(Line::from(vec![format!("  {n:>2} ").fg(t.dim), Span::from(format!(" {:·<26} ", cut(&part, 26))).fg(t.accent).bg(t.mark).bold()]));
    }
    lines.push(Line::default());
    let odd = ask.typed.rsplit_once(' ').and_then(|(done, _)| done.split(' ').find(|w| words::find(w).is_none() && !w.bytes().all(|c| c.is_ascii_hexdigit())));
    match odd {
        Some(w) => lines.push(Line::from(format!("  {} is none of the words", cut(w, 20))).fg(t.warn)),
        None if ask.wrong.is_empty() => lines.push(Line::from("  the first four letters are enough, space completes a word").fg(t.dim)),
        None => lines.push(Line::from(format!("  {}", ask.wrong)).fg(t.warn)),
    }
    f.render_widget(Paragraph::new(lines), inside);
}

fn view<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    let Some(name) = app.view.as_ref().map(|v| v.name.clone()) else { return };
    let t = &look(app);
    let block = frame(t, cut(&name, area.width.saturating_sub(4) as usize), true);
    let inside = block.inner(area);
    wipe(f, t, area);
    app.buttons.clear();
    app.links.clear();
    app.spot = None;
    app.arts.clear();
    let (sharp, (cw, ch)) = (app.sharp(), (app.cell.0 as f32, app.cell.1 as f32));
    let Some(v) = &mut app.view else { return };
    if let Some(p) = v.image.as_ref().filter(|_| !inside.is_empty()) {
        let (wide, high) = (inside.width as u32, inside.height as u32);
        f.render_widget(block.title_bottom(Line::from(" esc to close ").fg(t.dim)), area);
        if sharp {
            let by = (wide as f32 * cw / p.width() as f32).min(high as f32 * ch / p.height() as f32).min(1.0);
            let spot = middle(inside, ((p.width() as f32 * by / cw) as u16).max(1), ((p.height() as f32 * by / ch) as u16).max(1));
            app.spot = Some(spot);
            return;
        }
        let small = picture::fit(p, wide, high * 2);
        let spot = middle(inside, small.width() as u16, small.height().div_ceil(2) as u16);
        return f.render_widget(Paragraph::new(blocks(&small, 0)), spot);
    }
    let rows = wrap(&v.text, inside.width.saturating_sub(2).max(1) as usize);
    v.high = (inside.height as usize).max(1);
    v.at = v.at.min(rows.len().saturating_sub(v.high));
    let hint = format!(" up, down, esc to close, {}% ", (v.at + v.high).min(rows.len()) * 100 / rows.len().max(1));
    f.render_widget(block.title_bottom(Line::from(hint).fg(t.dim)), area);
    let lines: Vec<Line> = rows.into_iter().skip(v.at).take(v.high).map(|r| Line::from(format!(" {}", &v.text[r]))).collect();
    f.render_widget(Paragraph::new(lines), inside);
}

fn settings<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    let Some(page) = &app.page else { return };
    let t = &look(app);
    let hint = Line::from(if page.choice.is_some() { " left, right, enter saves, esc keeps the old one " } else { " up, down, enter to change, esc to close " }).fg(t.dim);
    let block = frame(t, "settings".into(), page.typing.is_none()).title_bottom(hint);
    let mut inside = block.inner(area);
    wipe(f, t, area);
    f.render_widget(block, area);
    let nick = app.option("nick");
    let mut spot = None;
    if inside.height >= 20 && inside.width >= 30 {
        let name = if nick.is_empty() { short(&app.me) } else { nick };
        spot = header(f, app, inside, &app.me, name, vec!["this is how others see you".fg(t.dim)], true);
        inside.y += PICTURE.1 + 1;
        inside.height -= PICTURE.1 + 1;
    }
    let width = inside.width as usize;
    let mut lines = Vec::new();
    let mut top = 0;
    for (i, (key, label, _, _)) in SETTINGS.iter().enumerate() {
        if let Some(part) = PARTS.iter().find(|p| p.0 == *key) {
            lines.extend((i > 0).then(Line::default));
            lines.push(Line::from(part.1).fg(t.dim));
        }
        top = if i == page.at { lines.len() } else { top };
        let value = match *key {
            "picture" if app.pictures.contains_key(&app.me) => "set",
            "history" if page.choice.is_some() => &format!("< {} >", app.choices(key)[page.choice.unwrap_or(0)]),
            "passphrase" => "clove passphrase",
            "second" => "/second",
            "microphone" | "speakers" => app.sound(key),
            "nick" | "picture" if nick.is_empty() || *key == "picture" => "none",
            _ => app.option(key),
        };
        let sign = if i == page.at { '>' } else { ' ' };
        let line = Line::from(cut(&format!("{sign} {label:20}{value}"), width).to_string());
        lines.push(if i == page.at { line.fg(t.accent).bold() } else { line });
    }
    let about = SETTINGS[page.at].3;
    let about: Vec<Line> = wrap(about, width.saturating_sub(2).max(1)).into_iter().map(|r| Line::from(format!("  {}", &about[r])).fg(t.dim)).collect();
    let room = (inside.height as usize).saturating_sub(about.len() + 1).max(1);
    let skip = (top + 1).saturating_sub(room);
    let mut lines: Vec<Line> = lines.into_iter().skip(skip).take(room).collect();
    lines.push(Line::default());
    lines.extend(about);
    f.render_widget(Paragraph::new(lines), inside);
    app.spot = spot;
    app.arts.clear();
    app.links.clear();
}

fn status<W: Write>(f: &mut Frame, app: &mut App<W>, area: Rect) {
    app.buttons.push((Rect { x: 1, width: app.me.width() as u16, ..area }.intersection(area), "/address".into()));
    let t = &look(app);
    let hints = [(" /help", ""), ("  ctrl+o", " menu"), ("  ctrl+k", " find chat"), ("  ctrl+q", " quit ")];
    let hints = if app.option("hints") == "on" { &hints[..] } else { &[] };
    let wide: usize = hints.iter().map(|h| h.0.len() + h.1.len()).sum();
    let wait = if app.waiting > 0 { format!("{} waiting to be sent  ", app.waiting) } else { String::new() };
    let left = format!(" {}  {wait}{}", app.me, app.status);
    let room = area.width as usize;
    let gap = room.saturating_sub(left.width() + wide);
    let line = match gap {
        0 => Line::from(cut(&left, room)),
        _ => {
            let keys = hints.iter().flat_map(|h| [h.0.fg(t.accent), h.1.into()]);
            Line::from([left.into(), " ".repeat(gap).into()].into_iter().chain(keys).collect::<Vec<Span>>())
        }
    };
    f.render_widget(Paragraph::new(line).fg(t.dim), area);
}

pub fn draw<W: Write>(f: &mut Frame, app: &mut App<W>) {
    let [top, bottom] = Layout::vertical([Constraint::Min(0), Constraint::Length(1)]).areas(f.area());
    let t = &look(app);
    let area = f.area();
    f.buffer_mut().set_style(area, Style::new().fg(t.text).bg(t.back));
    app.ring = None;
    if app.hidden() {
        (app.rows, app.seen, app.other, app.spot) = ((Rect::ZERO, 0, 1), Default::default(), Rect::ZERO, None);
        app.buttons.clear();
        app.links.clear();
        app.arts.clear();
        app.faces.clear();
        return f.render_widget(Paragraph::new(logo(t)), middle(area, area.width, LOGO.len() as u16 / 2));
    }
    let wide = size(app.option("width"), LIST);
    let wide = if top.width < wide + 29 || app.option("list") == "off" { 0 } else { wide };
    let (left, right) = match app.option("list") {
        "right" => (Rect { x: top.right() - wide, width: wide, ..top }, Rect { width: top.width - wide, ..top }),
        _ => (Rect { width: wide, ..top }, Rect { x: top.x + wide, width: top.width - wide, ..top }),
    };
    let finding = matches!(app.mode, Mode::Find | Mode::Jump);
    let text: Vec<char> = if finding { app.find.chars().collect() } else { app.input.clone() };
    let cursor = if finding { text.len() } else { app.cursor };
    let (rows, row, x) = flow(&text, cursor, right.width.saturating_sub(4).max(1) as usize);
    let high = rows.len().min(6) as u16 + 2;
    let bar = match app.call {
        Some(_) if !app.ringing() => match right.height >= 24 {
            true => 5 + (right.width < 90) as u16 + 2 * (right.height >= ROOMY) as u16,
            false => 3,
        },
        _ if app.record.is_some() => if right.height >= 24 && right.width >= 75 { 5 } else { 3 },
        _ => 0,
    };
    let shown = match app.streaming() && right.width >= 44 {
        true if right.height >= 20 => match right.width >= 80 {
            true => 4 + (right.height >= ROOMY) as u16,
            false => 5 + 2 * (right.height >= ROOMY) as u16,
        },
        _ => 0,
    };
    let [calls, stream, talks, input] = Layout::vertical([Constraint::Length(bar), Constraint::Length(shown), Constraint::Min(0), Constraint::Length(high)]).areas(right);
    app.rows = (Rect::ZERO, 0, 1);
    app.buttons.clear();
    app.faces.clear();
    if wide > 0 {
        list(f, app, left);
    }
    app.other = Rect::ZERO;
    app.arts.clear();
    let beside = app.beside.filter(|b| *b != app.at && *b < app.chats.len() && talks.width >= SPLIT);
    let mut mine = talks;
    if let Some(b) = beside {
        let [left, right] = Layout::horizontal([Constraint::Fill(1), Constraint::Fill(1)]).areas(talks);
        let other = if app.flip { left } else { right };
        mine = if app.flip { right } else { left };
        let (at, count) = (std::mem::replace(&mut app.at, b), app.buttons.len());
        talk(f, app, other, false);
        app.buttons.truncate(count);
        app.at = at;
        app.other = other;
    }
    talk(f, app, mine, true);
    typing(f, app, input, rows, row, x);
    if app.page.is_some() || app.keys.is_some() {
        app.buttons.clear();
    }
    match app.call {
        Some(_) if !app.ringing() => calling(f, app, calls, shown > 0),
        _ => recording(f, app, calls),
    }
    streaming(f, app, stream);
    menu(f, app, talks);
    if app.page.is_some() || app.keys.is_some() || app.view.is_some() {
        app.faces.retain(|a| !a.0.intersects(talks));
    }
    if app.keys.is_some() {
        app.spot = None;
        app.arts.clear();
    }
    settings(f, app, talks);
    devices(f, app, talks);
    view(f, app, talks);
    sheet(f, app, talks);
    ringing(f, app, f.area());
    status(f, app, bottom);
    hover(f, app);
}
