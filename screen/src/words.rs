use std::sync::LazyLock;

static LIST: LazyLock<Vec<&str>> = LazyLock::new(|| include_str!("words.txt").lines().collect());

pub fn find(s: &str) -> Option<usize> {
    let at = LIST.partition_point(|w| *w < s);
    LIST.get(at).filter(|w| **w == s || (s.len() > 3 && w.starts_with(s))).map(|_| at)
}

pub fn whole(s: &str) -> Option<&'static str> {
    find(s).map(|n| LIST[n])
}

pub fn say(group: &str) -> Option<String> {
    let n = u32::from_str_radix(group, 16).ok().filter(|_| group.len() == 8)? as usize;
    Some(format!("{} {} {}", LIST[n >> 22], LIST[n >> 11 & 2047], LIST[n & 2047]))
}

pub fn hear(typed: &str) -> Option<String> {
    let all: Option<Vec<usize>> = typed.split_whitespace().map(find).collect();
    if let Some(n) = all.filter(|n| n.len() == 6 && n[0] < 1024 && n[3] < 1024) {
        return Some(n.chunks(3).map(|n| format!("{:08x}", n[0] << 22 | n[1] << 11 | n[2])).collect());
    }
    let letters: String = typed.split_whitespace().collect();
    (letters.len() == 16 && letters.bytes().all(|c| c.is_ascii_hexdigit())).then_some(letters)
}

pub fn halves(typed: &str) -> [String; 2] {
    let letters: String = typed.split_whitespace().collect();
    if letters.bytes().all(|c| c.is_ascii_hexdigit()) && letters.bytes().any(|c| c.is_ascii_digit()) {
        let (a, b) = letters.split_at(letters.len().min(8));
        return [a.into(), b.into()];
    }
    let mut parts = typed.splitn(4, ' ');
    let first: Vec<&str> = parts.by_ref().take(3).collect();
    [first.join(" "), parts.next().unwrap_or("").into()]
}
