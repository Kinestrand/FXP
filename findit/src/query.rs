use crate::format::ymd_to_unix;
use crate::model::{FileEntry, FileIndex};
use std::time::{SystemTime, UNIX_EPOCH};

/// Comparison operator for numeric/date filters.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CmpOp {
    Eq,
    Gt,
    Ge,
    Lt,
    Le,
}

/// Filter predicate on file size in bytes.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SizeFilter {
    Cmp(CmpOp, u64),
    Range(u64, u64),
}

impl SizeFilter {
    pub fn matches(&self, size: u64) -> bool {
        match *self {
            SizeFilter::Cmp(CmpOp::Eq, v) => size == v,
            SizeFilter::Cmp(CmpOp::Gt, v) => size > v,
            SizeFilter::Cmp(CmpOp::Ge, v) => size >= v,
            SizeFilter::Cmp(CmpOp::Lt, v) => size < v,
            SizeFilter::Cmp(CmpOp::Le, v) => size <= v,
            SizeFilter::Range(lo, hi) => size >= lo && size <= hi,
        }
    }
}

/// Filter predicate on last-modified Unix timestamp (seconds).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum DateFilter {
    Cmp(CmpOp, i64),
    Range(i64, i64),
}

impl DateFilter {
    pub fn matches(&self, ts: i64) -> bool {
        if ts <= 0 {
            return false;
        }
        match *self {
            DateFilter::Cmp(CmpOp::Eq, v) => ts >= v && ts < v + 86_400,
            DateFilter::Cmp(CmpOp::Gt, v) => ts > v,
            DateFilter::Cmp(CmpOp::Ge, v) => ts >= v,
            DateFilter::Cmp(CmpOp::Lt, v) => ts < v,
            DateFilter::Cmp(CmpOp::Le, v) => ts <= v,
            DateFilter::Range(lo, hi) => ts >= lo && ts <= hi,
        }
    }
}

/// A parsed query AST node.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum QueryExpr {
    And(Box<QueryExpr>, Box<QueryExpr>),
    Or(Box<QueryExpr>, Box<QueryExpr>),
    Not(Box<QueryExpr>),
    Substring(String),
    Wildcard(String),
    Ext(Vec<String>),
    Size(SizeFilter),
    Date(DateFilter),
    Path(String),
    IsDir(bool),
}

/// A parsed search query ready for evaluation and relevance scoring.
#[derive(Debug, Clone)]
pub struct Query {
    pub raw: String,
    pub expr: Option<QueryExpr>,
    pub positive_terms: Vec<String>,
}

impl Query {
    pub fn is_empty(&self) -> bool {
        self.expr.is_none()
    }

    pub fn matches(&self, index: &FileIndex, entry: &FileEntry) -> bool {
        match &self.expr {
            None => true,
            Some(e) => eval_expr(e, index, entry),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
enum Token {
    LParen,
    RParen,
    And,
    Or,
    Not,
    Word(String, bool),
}

fn tokenize(input: &str) -> Vec<Token> {
    let mut tokens = Vec::new();
    let chars: Vec<char> = input.chars().collect();
    let n = chars.len();
    let mut i = 0;

    while i < n {
        let c = chars[i];
        if c.is_whitespace() {
            i += 1;
            continue;
        }
        if c == '(' {
            tokens.push(Token::LParen);
            i += 1;
            continue;
        }
        if c == ')' {
            tokens.push(Token::RParen);
            i += 1;
            continue;
        }
        if c == '|' {
            if i + 1 < n && chars[i + 1] == '|' {
                i += 2;
            } else {
                i += 1;
            }
            tokens.push(Token::Or);
            continue;
        }
        if c == '&' && i + 1 < n && chars[i + 1] == '&' {
            tokens.push(Token::And);
            i += 2;
            continue;
        }
        if c == '!' {
            tokens.push(Token::Not);
            i += 1;
            continue;
        }
        if c == '"' {
            i += 1;
            let mut s = String::new();
            while i < n && chars[i] != '"' {
                s.push(chars[i]);
                i += 1;
            }
            if i < n && chars[i] == '"' {
                i += 1;
            }
            if !s.is_empty() {
                tokens.push(Token::Word(s, true));
            }
            continue;
        }

        let start = i;
        while i < n {
            let ch = chars[i];
            if ch.is_whitespace() || ch == '(' || ch == ')' || ch == '|' {
                break;
            }
            if ch == '&' && i + 1 < n && chars[i + 1] == '&' {
                break;
            }
            i += 1;
        }
        let word: String = chars[start..i].iter().collect();
        if word.is_empty() {
            continue;
        }

        if let Some(rest) = word.strip_prefix('-') {
            if !rest.is_empty() {
                tokens.push(Token::Not);
                tokens.push(Token::Word(rest.to_string(), false));
                continue;
            }
        }

        match word.as_str() {
            "AND" => tokens.push(Token::And),
            "OR" => tokens.push(Token::Or),
            "NOT" => tokens.push(Token::Not),
            _ => tokens.push(Token::Word(word, false)),
        }
    }

    tokens
}

struct Parser {
    tokens: Vec<Token>,
    pos: usize,
    now_unix: i64,
}

impl Parser {
    fn new(tokens: Vec<Token>, now_unix: i64) -> Self {
        Self {
            tokens,
            pos: 0,
            now_unix,
        }
    }

    fn peek(&self) -> Option<&Token> {
        self.tokens.get(self.pos)
    }

    fn next(&mut self) -> Option<Token> {
        if self.pos < self.tokens.len() {
            let t = self.tokens[self.pos].clone();
            self.pos += 1;
            Some(t)
        } else {
            None
        }
    }

    fn parse_or(&mut self) -> Option<QueryExpr> {
        let mut left = self.parse_and()?;
        while matches!(self.peek(), Some(Token::Or)) {
            self.next();
            if let Some(right) = self.parse_and() {
                left = QueryExpr::Or(Box::new(left), Box::new(right));
            }
        }
        Some(left)
    }

    fn parse_and(&mut self) -> Option<QueryExpr> {
        let mut left = self.parse_not()?;
        loop {
            match self.peek() {
                Some(Token::And) => {
                    self.next();
                    if let Some(right) = self.parse_not() {
                        left = QueryExpr::And(Box::new(left), Box::new(right));
                    }
                }
                Some(Token::Not) | Some(Token::LParen) | Some(Token::Word(_, _)) => {
                    if let Some(right) = self.parse_not() {
                        left = QueryExpr::And(Box::new(left), Box::new(right));
                    } else {
                        break;
                    }
                }
                _ => break,
            }
        }
        Some(left)
    }

    fn parse_not(&mut self) -> Option<QueryExpr> {
        if matches!(self.peek(), Some(Token::Not)) {
            self.next();
            let inner = self.parse_not()?;
            return Some(QueryExpr::Not(Box::new(inner)));
        }
        self.parse_primary()
    }

    fn parse_primary(&mut self) -> Option<QueryExpr> {
        match self.peek()? {
            Token::LParen => {
                self.next();
                let inner = self.parse_or();
                if matches!(self.peek(), Some(Token::RParen)) {
                    self.next();
                }
                inner
            }
            Token::Word(_, _) => {
                if let Some(Token::Word(w, quoted)) = self.next() {
                    Some(parse_atom(&w, quoted, self.now_unix))
                } else {
                    None
                }
            }
            _ => {
                self.next();
                None
            }
        }
    }
}

fn parse_atom(word: &str, quoted: bool, now_unix: i64) -> QueryExpr {
    if !quoted {
        if let Some((prefix, val)) = word.split_once(':') {
            let val_trimmed = val.trim();
            if !val_trimmed.is_empty() {
                match prefix.to_ascii_lowercase().as_str() {
                    "ext" | "extension" => {
                        let exts: Vec<String> = val_trimmed
                            .split([',', ';'])
                            .map(|e| e.trim().trim_start_matches('.').to_ascii_lowercase())
                            .filter(|e| !e.is_empty())
                            .collect();
                        if !exts.is_empty() {
                            return QueryExpr::Ext(exts);
                        }
                    }
                    "size" => {
                        if let Some(sf) = parse_size_filter(val_trimmed) {
                            return QueryExpr::Size(sf);
                        }
                    }
                    "date" | "dm" | "modified" => {
                        if let Some(df) = parse_date_filter(val_trimmed, now_unix) {
                            return QueryExpr::Date(df);
                        }
                    }
                    "path" | "dir" | "in" => {
                        return QueryExpr::Path(val_trimmed.to_lowercase());
                    }
                    "type" | "is" => match val_trimmed.to_ascii_lowercase().as_str() {
                        "dir" | "folder" | "directory" => return QueryExpr::IsDir(true),
                        "file" => return QueryExpr::IsDir(false),
                        _ => {}
                    },
                    _ => {}
                }
            }
        }
    }

    let lower = word.to_lowercase();
    if lower.contains('*') || lower.contains('?') {
        QueryExpr::Wildcard(lower)
    } else {
        QueryExpr::Substring(lower)
    }
}

/// Parse a human size literal such as `1024`, `10kb`, `1.5mb`, `2g`.
pub fn parse_size_bytes(s: &str) -> Option<u64> {
    let s = s.trim().to_ascii_lowercase();
    if s.is_empty() {
        return None;
    }
    let split_idx = s
        .find(|c: char| !c.is_ascii_digit() && c != '.')
        .unwrap_or(s.len());
    let num_part = &s[..split_idx];
    let unit_part = s[split_idx..].trim();
    let num: f64 = num_part.parse().ok()?;
    if num < 0.0 || !num.is_finite() {
        return None;
    }
    let mult: f64 = match unit_part {
        "" | "b" => 1.0,
        "k" | "kb" | "kib" => 1024.0,
        "m" | "mb" | "mib" => 1024.0 * 1024.0,
        "g" | "gb" | "gib" => 1024.0 * 1024.0 * 1024.0,
        "t" | "tb" | "tib" => 1024.0 * 1024.0 * 1024.0 * 1024.0,
        _ => return None,
    };
    Some((num * mult).round() as u64)
}

fn parse_size_filter(s: &str) -> Option<SizeFilter> {
    if let Some((a, b)) = s.split_once("..") {
        let lo = parse_size_bytes(a)?;
        let hi = parse_size_bytes(b)?;
        return Some(SizeFilter::Range(lo.min(hi), lo.max(hi)));
    }
    let (op, rest) = split_cmp_op(s);
    let val = parse_size_bytes(rest)?;
    Some(SizeFilter::Cmp(op, val))
}

fn parse_date_point(s: &str, now_unix: i64) -> Option<i64> {
    let s = s.trim().to_ascii_lowercase();
    if s == "today" {
        return Some(now_unix - now_unix.rem_euclid(86_400));
    }
    if s == "yesterday" {
        return Some(now_unix - now_unix.rem_euclid(86_400) - 86_400);
    }
    if s.len() >= 2 {
        let (num_s, unit) = s.split_at(s.len() - 1);
        if let Ok(n) = num_s.parse::<i64>() {
            let secs = match unit {
                "m" => Some(n * 60),
                "h" => Some(n * 3600),
                "d" => Some(n * 86_400),
                "w" => Some(n * 7 * 86_400),
                _ => None,
            };
            if let Some(delta) = secs {
                return Some(now_unix - delta);
            }
        }
    }
    let parts: Vec<&str> = s.split('-').collect();
    if parts.len() == 3 {
        let y: i32 = parts[0].parse().ok()?;
        let m: u32 = parts[1].parse().ok()?;
        let d: u32 = parts[2].parse().ok()?;
        return ymd_to_unix(y, m, d);
    }
    None
}

fn parse_date_filter(s: &str, now_unix: i64) -> Option<DateFilter> {
    if let Some((a, b)) = s.split_once("..") {
        let lo = parse_date_point(a, now_unix)?;
        let hi = parse_date_point(b, now_unix)? + 86_399;
        return Some(DateFilter::Range(lo.min(hi), lo.max(hi)));
    }
    let (op, rest) = split_cmp_op(s);
    let effective_op = if op == CmpOp::Eq {
        let lower = rest.trim().to_ascii_lowercase();
        let is_rel = lower == "today"
            || (lower.len() >= 2
                && lower[..lower.len() - 1].chars().all(|c| c.is_ascii_digit())
                && matches!(lower.as_bytes().last(), Some(b'm' | b'h' | b'd' | b'w')));
        if is_rel {
            CmpOp::Ge
        } else {
            CmpOp::Eq
        }
    } else {
        op
    };
    let ts = parse_date_point(rest, now_unix)?;
    let adjusted = if matches!(effective_op, CmpOp::Gt | CmpOp::Le) && rest.contains('-') {
        ts + 86_399
    } else {
        ts
    };
    Some(DateFilter::Cmp(effective_op, adjusted))
}

fn split_cmp_op(s: &str) -> (CmpOp, &str) {
    if let Some(r) = s.strip_prefix(">=") {
        (CmpOp::Ge, r)
    } else if let Some(r) = s.strip_prefix("<=") {
        (CmpOp::Le, r)
    } else if let Some(r) = s.strip_prefix('>') {
        (CmpOp::Gt, r)
    } else if let Some(r) = s.strip_prefix('<') {
        (CmpOp::Lt, r)
    } else if let Some(r) = s.strip_prefix('=') {
        (CmpOp::Eq, r)
    } else {
        (CmpOp::Eq, s)
    }
}

/// Parse a user query string into a `Query` using the current system time for relative dates.
pub fn parse_query(input: &str) -> Query {
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0);
    parse_query_at(input, now)
}

/// Parse a user query string with an explicit `now_unix` timestamp.
pub fn parse_query_at(input: &str, now_unix: i64) -> Query {
    let tokens = tokenize(input);
    let mut parser = Parser::new(tokens, now_unix);
    let mut expr = parser.parse_or();
    while parser.peek().is_some() {
        if let Some(extra) = parser.parse_or() {
            expr = Some(match expr {
                Some(e) => QueryExpr::And(Box::new(e), Box::new(extra)),
                None => extra,
            });
        }
    }
    let mut positive_terms = Vec::new();
    if let Some(ref e) = expr {
        collect_positive_terms(e, false, &mut positive_terms);
    }
    Query {
        raw: input.to_string(),
        expr,
        positive_terms,
    }
}

fn collect_positive_terms(expr: &QueryExpr, negated: bool, out: &mut Vec<String>) {
    match expr {
        QueryExpr::And(a, b) | QueryExpr::Or(a, b) => {
            collect_positive_terms(a, negated, out);
            collect_positive_terms(b, negated, out);
        }
        QueryExpr::Not(inner) => collect_positive_terms(inner, !negated, out),
        QueryExpr::Substring(s) if !negated => out.push(s.clone()),
        QueryExpr::Wildcard(w) if !negated => {
            let cleaned: String = w.chars().filter(|&c| c != '*' && c != '?').collect();
            if !cleaned.is_empty() {
                out.push(cleaned);
            }
        }
        QueryExpr::Path(p) if !negated => out.push(p.clone()),
        _ => {}
    }
}

fn lazy_meta_size_modified(index: &FileIndex, entry: &FileEntry) -> (u64, i64) {
    if entry.has_meta() {
        return (entry.size, entry.modified);
    }
    let path = index.resolve_path(entry);
    match std::fs::metadata(&path) {
        Ok(m) => {
            let size = if entry.is_dir() { 0 } else { m.len() };
            let modified = crate::indexer::system_time_to_unix(m.modified());
            (size, modified)
        }
        Err(_) => (0, 0),
    }
}

fn eval_expr(expr: &QueryExpr, index: &FileIndex, entry: &FileEntry) -> bool {
    match expr {
        QueryExpr::And(a, b) => eval_expr(a, index, entry) && eval_expr(b, index, entry),
        QueryExpr::Or(a, b) => eval_expr(a, index, entry) || eval_expr(b, index, entry),
        QueryExpr::Not(inner) => !eval_expr(inner, index, entry),
        QueryExpr::Substring(pat) => {
            if pat.contains('\\') || pat.contains('/') {
                index.resolve_path(entry).to_lowercase().contains(pat.as_str())
            } else {
                entry.name_lower().contains(pat.as_str())
            }
        }
        QueryExpr::Wildcard(pat) => {
            if pat.contains('\\') || pat.contains('/') {
                let path_lower = index.resolve_path(entry).to_lowercase();
                wildcard_match(pat, &path_lower)
            } else {
                wildcard_match(pat, entry.name_lower())
            }
        }
        QueryExpr::Ext(exts) => {
            let e = entry.ext_lower();
            !e.is_empty() && exts.iter().any(|x| x == e)
        }
        QueryExpr::Size(sf) => {
            if entry.is_dir() {
                return false;
            }
            let (size, _) = lazy_meta_size_modified(index, entry);
            sf.matches(size)
        }
        QueryExpr::Date(df) => {
            let (_, modified) = lazy_meta_size_modified(index, entry);
            df.matches(modified)
        }
        QueryExpr::Path(pat) => {
            let path_lower = index.resolve_path(entry).to_lowercase();
            if pat.contains('*') || pat.contains('?') {
                wildcard_match(pat, &path_lower)
            } else {
                path_lower.contains(pat.as_str())
            }
        }
        QueryExpr::IsDir(want_dir) => entry.is_dir() == *want_dir,
    }
}

/// Iterative O(n*m) wildcard matcher supporting `*` and `?`.
pub fn wildcard_match(pattern: &str, text: &str) -> bool {
    let p: Vec<char> = pattern.chars().collect();
    let t: Vec<char> = text.chars().collect();
    let (mut pi, mut ti) = (0usize, 0usize);
    let mut star_pi: Option<usize> = None;
    let mut star_ti: usize = 0;

    while ti < t.len() {
        if pi < p.len() && (p[pi] == '?' || p[pi] == t[ti]) {
            pi += 1;
            ti += 1;
        } else if pi < p.len() && p[pi] == '*' {
            star_pi = Some(pi);
            star_ti = ti;
            pi += 1;
        } else if let Some(sp) = star_pi {
            pi = sp + 1;
            star_ti += 1;
            ti = star_ti;
        } else {
            return false;
        }
    }

    while pi < p.len() && p[pi] == '*' {
        pi += 1;
    }
    pi == p.len()
}
