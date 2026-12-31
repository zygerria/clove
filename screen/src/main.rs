mod app;
mod config;
mod draw;
mod emoji;
mod picture;
mod words;
#[cfg(test)]
mod test;

use app::App;
use picture::Way;
use ratatui_core::terminal::Terminal;
use ratatui_crossterm::CrosstermBackend;
use ratatui_crossterm::crossterm::event::{self, Event, MouseEventKind};
use ratatui_crossterm::crossterm::style::Print;
use ratatui_crossterm::crossterm::{cursor, execute, terminal};
use std::fs::File;
use std::io::{BufRead, BufReader, Read, Stdout, Write, stdin, stdout};
use std::os::fd::FromRawFd;
use std::os::unix::net::UnixStream;
use std::sync::mpsc;
use std::thread;
use std::time::{Duration, SystemTime};

enum Input {
    Core(String),
    Gone,
    Term(Event),
}

fn enter() -> Terminal<CrosstermBackend<Stdout>> {
    let _ = terminal::enable_raw_mode();
    let _ = execute!(stdout(), terminal::EnterAlternateScreen);
    let Ok(term) = Terminal::new(CrosstermBackend::new(stdout())) else {
        restore();
        std::process::exit(1);
    };
    let _ = execute!(stdout(), event::EnableBracketedPaste, event::EnableFocusChange, Print("\x1b[?1002h\x1b[?1003h\x1b[?1006h"));
    term
}

fn way() -> Option<Way> {
    picture::way(|k| std::env::var(k).unwrap_or_default()).filter(|w| *w == Way::Kitty || cell().is_some())
}

fn cell() -> Option<(u16, u16)> {
    let s = terminal::window_size().ok()?;
    Some((s.width.checked_div(s.columns)?, s.height.checked_div(s.rows)?)).filter(|c| c.0 > 0 && c.1 > 0)
}

fn restore() {
    if way() == Some(Way::Kitty) {
        let _ = execute!(stdout(), Print(picture::FORGET));
    }
    let _ = execute!(stdout(), event::DisableBracketedPaste, event::DisableFocusChange, Print("\x1b[?1006l\x1b[?1003l\x1b[?1002l"));
    let _ = execute!(stdout(), terminal::SetTitle(""), terminal::LeaveAlternateScreen, cursor::Show);
    let _ = terminal::disable_raw_mode();
}

fn puzzle(wide: &str, high: &str) -> Option<()> {
    let mut raw = Vec::new();
    stdin().take(1 << 20).read_to_end(&mut raw).ok()?;
    stdout().write_all(&picture::puzzle(&raw, wide.parse().ok()?, high.parse().ok()?)?).ok()
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if let [_, what, wide, high] = &args[..]
        && what == "picture"
    {
        std::process::exit(puzzle(wide, high).is_none() as i32);
    }
    let core = unsafe { UnixStream::from_raw_fd(3) };
    let (Ok(from), Ok(_)) = (core.try_clone(), core.peer_addr()) else {
        eprintln!("start clove instead, it opens this screen by itself");
        std::process::exit(1);
    };
    let (tx, rx) = mpsc::channel();
    let keys = tx.clone();
    let say = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |why| {
        restore();
        say(why);
    }));
    let mut term = enter();
    thread::spawn(move || {
        let mut from = BufReader::new(from);
        let mut line = Vec::new();
        while from.read_until(b'\n', &mut line).is_ok_and(|n| n > 0) {
            let text = String::from_utf8_lossy(&line).trim_end_matches('\n').to_string();
            if tx.send(Input::Core(text)).is_err() {
                return;
            }
            line.clear();
        }
        let _ = tx.send(Input::Gone);
    });
    thread::spawn(move || {
        while let Ok(e) = event::read() {
            if keys.send(Input::Term(e)).is_err() {
                return;
            }
        }
    });
    let mut app = App::new(core);
    app.pixels = Some(unsafe { File::from_raw_fd(4) });
    app.way = way();
    let (mut last, mut title) = (Vec::new(), String::new());
    let mut active = SystemTime::now();
    let mut stale = true;
    while !app.quit {
        if app.locked {
            restore();
            app.lock();
            while app.locked {
                match rx.recv() {
                    Ok(Input::Core(s)) => app.core(&s),
                    Ok(Input::Term(_)) => {}
                    _ => return,
                }
            }
            term = enter();
            app.bell = false;
            title.clear();
            active = SystemTime::now();
            stale = true;
        }
        if app.way.is_some() {
            app.cell = cell().unwrap_or(app.cell);
        }
        let steady = stale && app.way.is_some();
        if steady {
            let _ = execute!(stdout(), terminal::BeginSynchronizedUpdate);
        }
        if std::mem::take(&mut stale) && term.draw(|f| draw::draw(f, &mut app)).is_err() {
            break;
        }
        app.place();
        if std::mem::take(&mut app.dirty) && (term.clear().is_err() || term.draw(|f| draw::draw(f, &mut app)).is_err()) {
            break;
        }
        if !app.ink.is_empty() {
            let _ = execute!(stdout(), Print(std::mem::take(&mut app.ink)));
        }
        if steady {
            let _ = execute!(stdout(), terminal::EndSynchronizedUpdate);
        }
        if app.title() != title {
            title = app.title();
            let _ = execute!(stdout(), terminal::SetTitle(&title));
        }
        if std::mem::take(&mut app.bell) {
            let _ = execute!(stdout(), Print("\x07"));
        }
        if app.call.is_some() {
            active = SystemTime::now();
        }
        let idle = active.elapsed().unwrap_or_default().as_secs();
        let left = app.patience().map_or(3600, |p| p.saturating_sub(idle).max(1));
        let wait = if app.ringing() { 3 } else { left };
        let first = match rx.recv_timeout(Duration::from_secs(wait)) {
            Ok(one) => Some(one),
            Err(mpsc::RecvTimeoutError::Timeout) => None,
            Err(_) => break,
        };
        app.bell = first.is_none() && app.ringing();
        let idle = active.elapsed().unwrap_or_default().as_secs();
        app.locked = app.patience().is_some_and(|p| idle >= p);
        stale = first.is_none();
        for one in first.into_iter().chain(rx.try_iter()) {
            match one {
                Input::Core(s) => {
                    stale = true;
                    app.core(&s);
                }
                Input::Term(_) if app.locked => {}
                Input::Term(Event::Mouse(m)) if m.kind == MouseEventKind::Moved => stale |= app.hover(m.column, m.row),
                Input::Term(e) => {
                    stale = true;
                    if !matches!(e, Event::FocusGained | Event::FocusLost | Event::Resize(..)) {
                        active = SystemTime::now();
                    }
                    app.term(e);
                }
                Input::Gone => {
                    last = app.farewell();
                    app.quit = true;
                }
            }
        }
    }
    restore();
    for l in last {
        println!("{l}");
    }
}
