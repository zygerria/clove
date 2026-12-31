use image::metadata::Orientation;
use image::imageops::ColorMap;
use image::{DynamicImage, ImageDecoder, ImageFormat, ImageReader, Limits, Rgb, RgbImage, imageops};
use ratatui_core::layout::Rect;
use std::fmt::Write;
use std::io::Cursor;

pub const SHOWN: u32 = 240;
pub const SENT: u32 = 192;
pub const BIG: u32 = 960;
pub const FACE: u32 = 96;

fn decode(raw: &[u8], most: u32) -> Option<DynamicImage> {
    let mut from = ImageReader::new(Cursor::new(raw)).with_guessed_format().ok()?;
    let mut limits = Limits::default();
    limits.max_image_width = Some(most);
    limits.max_image_height = Some(most);
    limits.max_alloc = Some(most as u64 * most as u64 * 4);
    from.limits(limits);
    let mut from = from.into_decoder().ok()?;
    let turn = from.orientation().unwrap_or(Orientation::NoTransforms);
    let mut image = DynamicImage::from_decoder(from).ok()?;
    image.apply_orientation(turn);
    Some(image)
}

fn flat(image: &DynamicImage, under: u32) -> RgbImage {
    let image = image.to_rgba8();
    RgbImage::from_fn(image.width(), image.height(), |x, y| {
        let [r, g, b, a] = image.get_pixel(x, y).0;
        Rgb([r, g, b].map(|c| ((c as u32 * a as u32 + under * (255 - a as u32)) / 255) as u8))
    })
}

pub fn load(raw: &[u8], most: u32, side: u32) -> Option<RgbImage> {
    let image = decode(raw, most)?;
    let (w, h) = (image.width(), image.height());
    let edge = w.min(h);
    let image = image.crop_imm((w - edge) / 2, (h - edge) / 2, edge, edge);
    Some(flat(&image.resize_exact(side, side, imageops::FilterType::Triangle), 0))
}

pub fn whole(raw: &[u8], most: u32) -> Option<RgbImage> {
    let image = decode(raw, most)?;
    let small = image.width() <= BIG && image.height() <= BIG;
    Some(flat(&if small { image } else { image.resize(BIG, BIG, imageops::FilterType::Triangle) }, 0))
}

pub fn puzzle(raw: &[u8], wide: u32, high: u32) -> Option<Vec<u8>> {
    let image = scale(&flat(&decode(raw, 2000)?, 255), wide, high, f32::MAX);
    let (w, h) = (u16::try_from(image.width()).ok()?, u16::try_from(image.height()).ok()?);
    Some([&w.to_be_bytes()[..], &h.to_be_bytes(), image.as_raw()].concat())
}

pub fn fit(image: &RgbImage, wide: u32, high: u32) -> RgbImage {
    scale(image, wide, high, 1.0)
}

fn scale(image: &RgbImage, wide: u32, high: u32, most: f32) -> RgbImage {
    let (w, h) = (image.width() as f32, image.height() as f32);
    let by = (wide as f32 / w).min(high as f32 / h).min(most);
    let side = |n: f32| ((n * by).round() as u32).max(1);
    imageops::resize(image, side(w), side(h), imageops::FilterType::Triangle)
}

pub fn png(image: &RgbImage) -> Option<Vec<u8>> {
    let mut out = Cursor::new(Vec::new());
    image.write_to(&mut out, ImageFormat::Png).ok()?;
    Some(out.into_inner())
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Way {
    Kitty,
    Sixel,
}

pub fn way(env: impl Fn(&str) -> String) -> Option<Way> {
    let term = env("TERM");
    let starts = |all: &[&str]| all.iter().any(|t| term.starts_with(t));
    match () {
        _ if starts(&["xterm-kitty", "xterm-ghostty"]) => Some(Way::Kitty),
        _ if starts(&["foot", "mlterm", "contour"]) => Some(Way::Sixel),
        _ if starts(&["xterm", "wezterm"]) && (env("TERM_PROGRAM") == "WezTerm" || !env("KONSOLE_VERSION").is_empty()) => Some(Way::Sixel),
        _ => None,
    }
}

pub const FORGET: &str = "\x1b_Ga=d,d=A,q=2\x1b\\";

pub fn base64(raw: &[u8]) -> String {
    let all = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(raw.len() * 4 / 3 + 4);
    for part in raw.chunks(3) {
        let n = (0..3).fold(0u32, |n, i| n << 8 | *part.get(i).unwrap_or(&0) as u32);
        for i in 0..4 {
            out.push(if i <= part.len() { all[(n >> (18 - 6 * i) & 63) as usize] as char } else { '=' });
        }
    }
    out
}

pub fn paint(way: Way, image: &RgbImage, r: Rect, cell: (u16, u16)) -> String {
    let body = match way {
        Way::Kitty => kitty(image, r),
        Way::Sixel => sixel(image, r.width as u32 * cell.0 as u32, r.height as u32 * cell.1 as u32),
    };
    format!("\x1b7\x1b[{};{}H{body}\x1b8", r.y + 1, r.x + 1)
}

fn kitty(image: &RgbImage, r: Rect) -> String {
    let data = base64(&png(image).unwrap_or_default());
    let mut out = String::new();
    for (i, at) in (0..data.len()).step_by(4096).enumerate() {
        let end = data.len().min(at + 4096);
        let head = if i == 0 { format!("a=T,f=100,C=1,c={},r={},", r.width, r.height) } else { String::new() };
        let _ = write!(out, "\x1b_G{head}q=2,m={};{}\x1b\\", (end < data.len()) as u8, &data[at..end]);
    }
    out
}

struct Cube;

const STEPS: [u32; 3] = [5, 6, 5];

impl ColorMap for Cube {
    type Color = Rgb<u8>;

    fn index_of(&self, c: &Rgb<u8>) -> usize {
        (0..3).fold(0, |n, i| n * (STEPS[i] + 1) + (c.0[i] as u32 * STEPS[i] + 127) / 255) as usize
    }

    fn map_color(&self, c: &mut Rgb<u8>) {
        for i in 0..3 {
            c.0[i] = ((c.0[i] as u32 * STEPS[i] + 127) / 255 * 255 / STEPS[i]) as u8;
        }
    }
}

fn sixel(image: &RgbImage, wide: u32, high: u32) -> String {
    let mut image = imageops::resize(image, wide, high, imageops::FilterType::Triangle);
    imageops::dither(&mut image, &Cube);
    let dots: Vec<usize> = image.pixels().map(|p| Cube.index_of(p)).collect();
    let mut out = format!("\x1bP0;1;0q\"1;1;{wide};{high}");
    for n in 0..252 {
        let _ = write!(out, "#{n};2;{};{};{}", n / 42 * 20, (n / 6 % 7 * 100 + 3) / 6, n % 6 * 20);
    }
    for band in dots.chunks(wide as usize * 6) {
        let mut used = [false; 252];
        band.iter().for_each(|d| used[*d] = true);
        for color in (0..252).filter(|c| used[*c]) {
            let _ = write!(out, "#{color}");
            let (mut last, mut run) = (0, 0);
            for x in 0..=wide as usize {
                let bits = (0..6).filter(|y| band.get(y * wide as usize + x).is_some_and(|d| *d == color && x < wide as usize)).fold(0, |n, y| n | 1u8 << y);
                if x == wide as usize || (bits != last && run > 0) {
                    let dot = (63 + last) as char;
                    let _ = if run > 3 { write!(out, "!{run}{dot}") } else { write!(out, "{}", dot.to_string().repeat(run)) };
                    run = 0;
                }
                (last, run) = (bits, run + 1);
            }
            out.push('$');
        }
        out.push('-');
    }
    out + "\x1b\\"
}

pub fn unbase64(s: &str) -> Vec<u8> {
    let (mut out, mut bits, mut n) = (Vec::new(), 0u32, 0);
    for c in s.bytes() {
        let v = match c {
            b'A'..=b'Z' => c - b'A',
            b'a'..=b'z' => c - b'a' + 26,
            b'0'..=b'9' => c - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => break,
        };
        bits = bits << 6 | v as u32;
        n += 6;
        if n >= 8 {
            n -= 8;
            out.push((bits >> n) as u8);
        }
    }
    out
}
