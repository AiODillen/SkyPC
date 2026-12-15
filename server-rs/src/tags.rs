//! Names and tags.
//!
//! A tag is `display#NNNN`: a display name (1 to 10 characters, defaulting to the hero's name)
//! and a number 1000 to 9999 fixed at registration. Names are restricted to the game's own name
//! characters per region and normalised (NFKC, outer spaces trimmed) before anything else.
//!
//! Look-alikes: two names are the *same name* when their [`skeleton`] is equal: case folded,
//! accents folded to the base letter (`é`/`e`, `ß`/`ss`, `œ`/`oe`), punctuation and spaces
//! dropped, digits mapped to the letters they resemble (`0`/`o`, `1`/`l`/`i`, `2`/`z`, `3`/`e`,
//! `4`/`a`, `5`/`s`, `6`/`9`/`g`, `7`/`t`, `8`/`b`), `rn`/`m`, `vv`/`w`. Numbers are unique per
//! skeleton, so `Ash#1234`, `A5H#1234` and `A-sh#1234` can never all exist; each tag keeps its
//! own spelling. Characters outside the allowed set (Cyrillic or Greek look-alikes, zero-width
//! and control characters, `#`) are refused outright, and a name needs a letter or digit.
//!
//! **Character set** (an explicit allow-list, checked after NFKC):
//! - EU and US: ASCII letters and digits, single inner spaces, `.`, `-`, `'`, and the accented
//!   letters of the game's Western name set: the Latin-1 Supplement letters (`À`-`ÿ` without
//!   `×` and `÷`) and `Œ`/`œ` from Latin Extended-A.
//! - JP: not supported yet (this port targets the EU ROM). TODO: the JP game set (kana) with
//!   kana-specific look-alike rules; until then JP names are ASCII only and non-ASCII is refused.
//!
//! A deny list ([`NameFilter`], `Config::name_denylist`) refuses names whose skeleton contains
//! a listed word.
use std::path::Path;

use unicode_normalization::UnicodeNormalization;

use crate::config::ConfigError;

/// Accented letters of the game's EU/US name set (Latin-1 Supplement letters and `Œ`, `œ`).
pub const WESTERN_LETTERS: &str = "ÀÁÂÃÄÅÆÇÈÉÊËÌÍÎÏÐÑÒÓÔÕÖØÙÚÛÜÝÞßàáâãäåæçèéêëìíîïðñòóôõöøùúûüýþÿŒœ";

/// Largest deny-list file read, bytes.
const DENYLIST_MAX_BYTES: u64 = 1 << 20;

/// Most characters in a name (the game's hero name limit).
pub const NAME_MAX_CHARS: usize = 10;

/// Raw input longer than this many bytes is refused before normalisation (bounds the work).
const RAW_MAX_BYTES: usize = 64;

/// The ROM region of the client; decides which name characters are allowed.
#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Deserialize, serde::Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Region {
    /// Europe.
    Eu,
    /// North America.
    Us,
    /// Japan.
    Jp,
}

/// Why a name was refused.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum NameError {
    /// Nothing left after trimming.
    Empty,
    /// More than [`NAME_MAX_CHARS`] characters.
    TooLong,
    /// A character outside the region's set, or two spaces in a row.
    BadChar,
    /// No letter or digit at all.
    NoLetter,
}

impl std::fmt::Display for NameError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::Empty => "empty name",
            Self::TooLong => "name too long",
            Self::BadChar => "character not allowed",
            Self::NoLetter => "name needs a letter or digit",
        })
    }
}

impl std::error::Error for NameError {}

/// Normalise and check a name: NFKC, trim outer spaces, 1 to 10 characters from the region's
/// set, no two spaces in a row. The result is the spelling that is stored and shown.
///
/// # Errors
/// [`NameError`] when the name is empty, too long or has a character outside the set.
pub fn normalise_name(raw: &str, region: Region) -> Result<String, NameError> {
    if raw.len() > RAW_MAX_BYTES {
        return Err(NameError::TooLong);
    }
    let n: String = raw.nfkc().collect();
    let t = n.trim_matches(' ');
    if t.is_empty() {
        return Err(NameError::Empty);
    }
    if t.chars().count() > NAME_MAX_CHARS {
        return Err(NameError::TooLong);
    }
    let mut prev_space = false;
    for c in t.chars() {
        if !allowed(c, region) || (c == ' ' && prev_space) {
            return Err(NameError::BadChar);
        }
        prev_space = c == ' ';
    }
    if !t.chars().any(char::is_alphanumeric) {
        return Err(NameError::NoLetter);
    }
    Ok(t.to_string())
}

/// True if `name` is already in the form [`normalise_name`] gives for some region.
#[must_use]
pub fn is_normal(name: &str) -> bool {
    [Region::Eu, Region::Us, Region::Jp]
        .into_iter()
        .any(|r| normalise_name(name, r).is_ok_and(|n| n == name))
}

fn allowed(c: char, region: Region) -> bool {
    let ascii = c.is_ascii_alphanumeric() || matches!(c, ' ' | '.' | '-' | '\'');
    match region {
        Region::Eu | Region::Us => ascii || WESTERN_LETTERS.contains(c),
        // TODO: the JP name set (kana) with kana look-alike rules; this port targets the EU ROM.
        Region::Jp => ascii,
    }
}

/// An accented letter (lower case) folded to its base letters.
fn fold_accent(c: char) -> Option<&'static str> {
    Some(match c {
        'à' | 'á' | 'â' | 'ã' | 'ä' | 'å' => "a",
        'æ' => "ae",
        'ç' => "c",
        'è' | 'é' | 'ê' | 'ë' => "e",
        'ì' | 'í' | 'î' | 'ï' => "i",
        'ð' => "d",
        'ñ' => "n",
        'ò' | 'ó' | 'ô' | 'õ' | 'ö' | 'ø' => "o",
        'ù' | 'ú' | 'û' | 'ü' => "u",
        'ý' | 'ÿ' => "y",
        'þ' => "p",
        'ß' => "ss",
        'œ' => "oe",
        _ => return None,
    })
}

/// The comparison key of a (normalised) name: names with the same skeleton are the same name.
/// Only `a`-`z` remain.
#[must_use]
pub fn skeleton(name: &str) -> String {
    let mut out = String::with_capacity(name.len());
    for c in name.chars().flat_map(char::to_lowercase) {
        if let Some(base) = fold_accent(c) {
            out.push_str(base);
            continue;
        }
        let m = match c {
            '0' => 'o',
            '1' | 'l' => 'i',
            '2' => 'z',
            '3' => 'e',
            '4' => 'a',
            '5' => 's',
            '6' | '9' => 'g',
            '7' => 't',
            '8' => 'b',
            c if c.is_ascii_lowercase() => c,
            _ => continue,
        };
        out.push(m);
    }
    out.replace("rn", "m").replace("vv", "w")
}

/// Words no name may contain: matched as substrings of the name's [`skeleton`] (the words are
/// skeletonised too, so look-alike spellings are caught).
#[derive(Debug, Clone, Default)]
pub struct NameFilter {
    words: Vec<String>,
}

impl NameFilter {
    /// A filter from words; blank lines and lines starting with `#` are skipped.
    pub fn from_words<I, S>(words: I) -> Self
    where
        I: IntoIterator<Item = S>,
        S: AsRef<str>,
    {
        let words = words
            .into_iter()
            .filter_map(|w| {
                let w = w.as_ref().trim();
                if w.is_empty() || w.starts_with('#') {
                    return None;
                }
                let sk = skeleton(&w.nfkc().collect::<String>());
                (!sk.is_empty()).then_some(sk)
            })
            .collect();
        Self { words }
    }

    /// Load a deny-list file: one lowercase word per line (UTF-8, at most 1 MiB).
    ///
    /// # Errors
    /// [`ConfigError`] if the file cannot be read or is too large.
    pub fn load(path: &Path) -> Result<Self, ConfigError> {
        let meta = std::fs::metadata(path)
            .map_err(|e| ConfigError(format!("name_denylist {}: {e}", path.display())))?;
        if meta.len() > DENYLIST_MAX_BYTES {
            return Err(ConfigError("name_denylist is larger than 1 MiB".into()));
        }
        let text = std::fs::read_to_string(path)
            .map_err(|e| ConfigError(format!("name_denylist {}: {e}", path.display())))?;
        Ok(Self::from_words(text.lines()))
    }

    /// True if `name` contains no denied word.
    #[must_use]
    pub fn allows(&self, name: &str) -> bool {
        let sk = skeleton(name);
        !self.words.iter().any(|w| sk.contains(w.as_str()))
    }

    /// Number of words.
    #[must_use]
    pub fn len(&self) -> usize {
        self.words.len()
    }

    /// True if no word is listed.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.words.is_empty()
    }
}

/// A player's tag: name and number, shown as `Name#1234`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Tag {
    /// The display name.
    pub name: String,
    /// The number, 1000 to 9999 by default.
    pub number: u16,
}

impl std::fmt::Display for Tag {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}#{}", self.name, self.number)
    }
}

/// Why a tag was not assigned.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TagError {
    /// Every number of the name is taken or quarantined.
    NameFull,
    /// The name skeleton got `name_new_owners_per_hour` new owners in the last hour.
    NameBusy,
    /// The key already holds a tag (one tag per key).
    KeyHasTag,
    /// The name is not a normalised, allowed name.
    Invalid,
    /// Another key with the same 64-bit key id is registered.
    KeyIdTaken,
    /// The key is banned.
    Banned,
    /// The store failed or is overloaded.
    Unavailable,
}

/// Why a rename was refused.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RenameError {
    /// The key holds no tag.
    NoTag,
    /// The last rename was less than the rename interval ago.
    TooSoon,
    /// The new name is not a normalised, allowed name.
    Invalid,
    /// The new name with this key's number is taken or quarantined, or the name is full.
    Taken,
    /// The new name's skeleton got `name_new_owners_per_hour` new owners (created or renamed
    /// into it) in the last hour.
    NameBusy,
    /// The store failed or is overloaded.
    Unavailable,
}

#[cfg(test)]
mod tests {
    use std::path::Path;
    use std::sync::Arc;

    use rand::SeedableRng;
    use rand::rngs::StdRng;

    use super::*;
    use crate::clock::{Clock, TestClock};
    use crate::config::Config;
    use crate::store::Store;

    const T0: u64 = 1_800_000_000_000;
    const DAY: u64 = 86_400_000;

    fn key(i: u32) -> [u8; 32] {
        let mut k = [0u8; 32];
        k[..4].copy_from_slice(&i.to_be_bytes());
        k[31] = 1;
        k
    }

    fn store_with(config: &Config) -> Store {
        let clock = Arc::new(TestClock::new(T0));
        Store::open_with(
            Path::new(":memory:"),
            clock as Arc<dyn Clock>,
            config,
            Box::new(StdRng::seed_from_u64(7)),
        )
        .unwrap()
    }

    fn store() -> Store {
        // These tests fill names at one instant; the per-hour owner cap has its own test.
        store_with(&Config {
            name_new_owners_per_hour: 100_000,
            ..Config::default()
        })
    }

    /// A store whose names hold only two numbers (1000 and 1001).
    fn tiny() -> Store {
        store_with(&Config {
            tag_min: 1000,
            tag_max: 1001,
            max_owners_per_name: 2,
            ..Config::default()
        })
    }

    #[test]
    fn tag_number_in_range_and_unique_per_name() {
        let s = store();
        let mut seen = std::collections::HashSet::new();
        for i in 0..500 {
            let t = s.assign_tag(key(i), "Ash", T0).unwrap();
            assert_eq!(t.name, "Ash");
            assert!((1000..=9999).contains(&t.number), "{t}");
            assert!(seen.insert(t.number), "duplicate {t}");
        }
        let t = s.assign_tag(key(1000), "Misty", T0).unwrap();
        assert_eq!(t.to_string(), format!("Misty#{}", t.number));
        assert_eq!(Tag { name: "Ash".into(), number: 1234 }.to_string(), "Ash#1234");
    }

    #[test]
    fn name_full_after_9000() {
        let s = store();
        let mut seen = std::collections::HashSet::new();
        for i in 0..9000 {
            let t = s.assign_tag(key(i), "Ash", T0).unwrap();
            assert!(seen.insert(t.number));
        }
        assert_eq!(s.assign_tag(key(9000), "Ash", T0), Err(TagError::NameFull));
        // Look-alike spellings share the name's numbers, so they are full too.
        assert_eq!(s.assign_tag(key(9000), "ASH", T0), Err(TagError::NameFull));
        assert_eq!(s.assign_tag(key(9000), "A5h", T0), Err(TagError::NameFull));
        // Another name is unaffected.
        assert!(s.assign_tag(key(9000), "Misty", T0).is_ok());
    }

    #[test]
    fn non_ascii_look_alike_refused() {
        for region in [Region::Eu, Region::Us, Region::Jp] {
            // Characters outside the game's set (Cyrillic A, Greek O, zero-width space, dotless i,
            // Latin Extended-B) are refused outright.
            assert_eq!(normalise_name("\u{410}sh", region), Err(NameError::BadChar));
            assert_eq!(normalise_name("Br\u{39f}ck", region), Err(NameError::BadChar));
            assert_eq!(normalise_name("A\u{200b}sh", region), Err(NameError::BadChar));
            assert_eq!(normalise_name("L\u{131}l", region), Err(NameError::BadChar));
            assert_eq!(normalise_name("\u{1a0}sh", region), Err(NameError::BadChar));
        }
        let s = store();
        assert_eq!(s.assign_tag(key(5), "\u{410}sh", T0), Err(TagError::Invalid));
        assert_eq!(s.assign_tag(key(5), " Ash", T0), Err(TagError::Invalid));
    }

    #[test]
    fn accented_names_by_region() {
        // EU/US: the game's Latin-1 and Latin Extended-A letters.
        for region in [Region::Eu, Region::Us] {
            assert_eq!(normalise_name("Zo\u{e9}", region), Ok("Zo\u{e9}".to_string()));
            for n in ["J\u{fc}rgen", "Pe\u{f1}a", "Fran\u{e7}ois", "Stra\u{df}e", "C\u{153}ur", "\u{c9}lise"] {
                assert_eq!(normalise_name(n, region), Ok(n.to_string()), "{n}");
            }
            // Multiplication and division signs are in Latin-1 but are not letters.
            assert_eq!(normalise_name("A\u{d7}B", region), Err(NameError::BadChar));
            assert_eq!(normalise_name("A\u{f7}B", region), Err(NameError::BadChar));
        }
        // NFKC: a decomposed e + combining acute becomes the single letter; full-width folds.
        assert_eq!(normalise_name("Zoe\u{301}", Region::Eu), Ok("Zo\u{e9}".to_string()));
        assert_eq!(normalise_name("\u{ff3a}o\u{e9}", Region::Eu), Ok("Zo\u{e9}".to_string()));
        // JP: not supported yet (this port targets the EU ROM); non-ASCII refused.
        assert_eq!(normalise_name("Zo\u{e9}", Region::Jp), Err(NameError::BadChar));
        assert_eq!(normalise_name("Zoe", Region::Jp), Ok("Zoe".to_string()));
        // Accents fold to the base letter in the look-alike skeleton.
        assert_eq!(skeleton("Zo\u{e9}"), skeleton("Zoe"));
        assert_eq!(skeleton("Stra\u{df}e"), skeleton("Strasse"));
        assert_eq!(skeleton("C\u{153}ur"), skeleton("Coeur"));
        // So "Zoe" and "Zoé" share one number pool.
        let s = tiny();
        let a = s.assign_tag(key(1), "Zoe", T0).unwrap();
        let b = s.assign_tag(key(2), "Zo\u{e9}", T0).unwrap();
        assert_ne!(a.number, b.number);
        assert_eq!(s.assign_tag(key(3), "ZO\u{c9}", T0), Err(TagError::NameFull));
    }

    #[test]
    fn punctuation_and_digits_fold_into_pool() {
        assert_eq!(skeleton("Ash."), skeleton("Ash"));
        assert_eq!(skeleton("A-sh"), skeleton("Ash"));
        assert_eq!(skeleton("A sh"), skeleton("Ash"));
        assert_eq!(skeleton("Mr. Mime"), "mrmime");
        assert_eq!(skeleton("3"), skeleton("e"));
        assert_eq!(skeleton("4"), skeleton("a"));
        assert_eq!(skeleton("6"), skeleton("g"));
        assert_eq!(skeleton("9"), skeleton("g"));
        assert_eq!(skeleton("7"), skeleton("t"));
        // A name needs a letter or digit.
        for n in ["...", "- '", "'"] {
            assert_eq!(normalise_name(n, Region::Us), Err(NameError::NoLetter), "{n}");
        }
        let s = tiny();
        s.assign_tag(key(1), "Ash.", T0).unwrap();
        s.assign_tag(key(2), "A-sh", T0).unwrap();
        assert_eq!(s.assign_tag(key(3), "Ash", T0), Err(TagError::NameFull));
    }

    #[test]
    fn name_filter_denies_substrings_of_skeleton() {
        let f = NameFilter::from_words(["# comment", "", "BadWord", "  ", "x"]);
        assert!(!f.allows("Badword"));
        assert!(!f.allows("xBADW0RD"));
        assert!(!f.allows("Bad-Word"));
        assert!(!f.allows("B\u{e4}dword"));
        assert!(f.allows("Bad"));
        // "x" is a word too: any name with an x is refused.
        assert!(!f.allows("Max"));
        assert!(NameFilter::default().allows("Badword"));
        let dir = std::env::temp_dir().join(format!("skypc-filter-unit-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let p = dir.join("deny.txt");
        std::fs::write(&p, "badword\n").unwrap();
        assert!(!NameFilter::load(&p).unwrap().allows("BADWORD"));
        assert!(NameFilter::load(&dir.join("missing")).is_err());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn look_alike_names_share_one_number_pool() {
        let us = Region::Us;
        assert_eq!(normalise_name("Ash#1", us), Err(NameError::BadChar));
        assert_eq!(normalise_name("A\u{0}", us), Err(NameError::BadChar));
        assert_eq!(normalise_name("Ash  Ketch", us), Err(NameError::BadChar));
        // NFKC: full-width letters fold to ASCII; outer spaces are trimmed.
        assert_eq!(normalise_name("\u{ff21}sh", us), Ok("Ash".to_string()));
        assert_eq!(normalise_name(" Ash ", us), Ok("Ash".to_string()));
        assert_eq!(normalise_name("Mr. Mime", us), Ok("Mr. Mime".to_string()));
        // Length 1 to 10 characters.
        assert_eq!(normalise_name("", us), Err(NameError::Empty));
        assert_eq!(normalise_name("   ", us), Err(NameError::Empty));
        assert_eq!(normalise_name("A", us), Ok("A".to_string()));
        assert_eq!(normalise_name("Abcdefghij", us), Ok("Abcdefghij".to_string()));
        assert_eq!(normalise_name("Abcdefghijk", us), Err(NameError::TooLong));
        // JP is ASCII-only for now (kana: TODO).
        assert_eq!(normalise_name("\u{30a2}", Region::Jp), Err(NameError::BadChar));
        assert_eq!(normalise_name("Ash", Region::Eu), Ok("Ash".to_string()));
        // Case and digit/letter look-alikes compare equal.
        assert_eq!(skeleton("Ash"), skeleton("ASH"));
        assert_eq!(skeleton("Ash"), skeleton("A5h"));
        assert_eq!(skeleton("Bob"), skeleton("B0B"));
        assert_eq!(skeleton("Lil"), skeleton("1iI"));
        assert_eq!(skeleton("Mom"), skeleton("Rnom"));
        assert_eq!(skeleton("Wave"), skeleton("VVave"));
        assert_ne!(skeleton("Ash"), skeleton("Ask"));
        // So a look-alike spelling can never get a number already held by the name.
        let s = tiny();
        let t1 = s.assign_tag(key(1), "Ash", T0).unwrap();
        let t2 = s.assign_tag(key(2), "A5H", T0).unwrap();
        assert_ne!(t1.number, t2.number);
        assert_eq!(s.assign_tag(key(3), "ash", T0), Err(TagError::NameFull));
        // Nor can a rename take a look-alike display name with a number in use.
        let other = s.assign_tag(key(4), "Misty", T0).unwrap();
        let clash = if other.number == t1.number { "a5h" } else { "ASH" };
        assert_eq!(s.rename(key(4), clash, T0), Err(RenameError::Taken));
    }

    /// A distinct normal name per `i` (letters only, so no two share a skeleton).
    fn rname(i: u32) -> String {
        let l = |n: u32| char::from(b'A' + u8::try_from(n % 26).unwrap_or(0));
        format!("Q{}{}{}", l(i), l(i / 26), l(i / 676))
    }

    /// Rename account `i` into `to`, trying fresh accounts while the number collides (a rename
    /// keeps the tag number): the first result that is not `Taken`.
    fn rename_next(s: &Store, next: &mut u32, to: &str, now: u64) -> Result<Tag, RenameError> {
        loop {
            let i = *next;
            *next += 1;
            match s.rename(key(i), to, now) {
                Err(RenameError::Taken) => {}
                r => return r,
            }
        }
    }

    /// N2: registering under random names and renaming each into one skeleton does not get
    /// round the hourly new-owner cap.
    #[test]
    fn rename_into_a_name_obeys_the_hourly_owner_cap() {
        let s = store_with(&Config::default());
        for i in 0..400 {
            s.assign_tag(key(i), &rname(i), T0).unwrap();
        }
        let mut next = 0;
        for n in 0..60 {
            assert!(rename_next(&s, &mut next, "Ash", T0).is_ok(), "rename {n}");
        }
        assert_eq!(rename_next(&s, &mut next, "Ash", T0), Err(RenameError::NameBusy), "61st");
        assert_eq!(rename_next(&s, &mut next, "ASH", T0), Err(RenameError::NameBusy), "look-alike");
        assert_eq!(s.assign_tag(key(1000), "Ash", T0), Err(TagError::NameBusy), "register too");
        // Another name is not affected.
        assert!(rename_next(&s, &mut next, "Misty", T0).is_ok());
    }

    /// N2: created and renamed-in accounts count together, and the hour is a window.
    #[test]
    fn created_and_renamed_owners_share_the_cap_and_it_expires() {
        let s = store_with(&Config::default());
        for i in 0..300 {
            s.assign_tag(key(i), &rname(i), T0).unwrap();
        }
        for i in 1000..1030 {
            s.assign_tag(key(i), "Ash", T0).unwrap();
        }
        let mut next = 0;
        for n in 0..30 {
            assert!(rename_next(&s, &mut next, "Ash", T0).is_ok(), "rename {n}");
        }
        assert_eq!(s.assign_tag(key(2000), "Ash", T0), Err(TagError::NameBusy));
        assert_eq!(rename_next(&s, &mut next, "Ash", T0), Err(RenameError::NameBusy));
        let later = T0 + 3_600_001;
        assert!(s.assign_tag(key(2000), "Ash", later).is_ok(), "an hour on");
        assert!(rename_next(&s, &mut next, "Ash", later).is_ok());
    }

    /// N2: a normal rename (an old account, an unsaturated name) still works, also into a name
    /// that is busy with other people's renames only up to the cap.
    #[test]
    fn a_normal_rename_still_works() {
        let s = store_with(&Config::default());
        s.assign_tag(key(1), "Brock", T0).unwrap();
        let later = T0 + 40 * DAY;
        let t = s.rename(key(1), "Ash", later).unwrap();
        assert_eq!(t.name, "Ash");
        // A rename within the same skeleton (case) never counts against the cap.
        assert!(s.rename(key(1), "ASH", later + 31 * DAY).is_ok());
    }

    #[test]
    fn freed_number_quarantined_60_days() {
        let s = tiny();
        let a = s.assign_tag(key(1), "Ash", T0).unwrap();
        let b = s.assign_tag(key(2), "Ash", T0).unwrap();
        assert_ne!(a.number, b.number);
        assert_eq!(s.assign_tag(key(3), "Ash", T0), Err(TagError::NameFull));
        s.delete_key(key(1), T0).unwrap();
        assert_eq!(s.assign_tag(key(3), "Ash", T0 + 60 * DAY - 1), Err(TagError::NameFull));
        let c = s.assign_tag(key(3), "Ash", T0 + 60 * DAY).unwrap();
        assert_eq!(c.number, a.number);
    }

    #[test]
    fn second_tag_for_same_key_refused() {
        let s = store();
        s.assign_tag(key(1), "Ash", T0).unwrap();
        assert_eq!(s.assign_tag(key(1), "Ash", T0), Err(TagError::KeyHasTag));
        assert_eq!(s.assign_tag(key(1), "Misty", T0), Err(TagError::KeyHasTag));
    }

    #[test]
    fn key_id_collision_refused() {
        let s = store();
        let victim = key(1);
        let other = key(2);
        let other_id = crate::auth::key_id(&other);
        // Two keys with the same 64-bit id cannot be found; plant one directly.
        s.call(move |db| {
            db.conn()
                .execute(
                    "INSERT INTO accounts (key, key_id, name, display, display_skel, number, created_ms) \
                     VALUES (?1, ?2, 'Ash', 'Ash', 'ash', 1000, 0)",
                    rusqlite::params![victim.as_slice(), other_id.as_slice()],
                )
                .unwrap();
        })
        .unwrap();
        assert_eq!(s.assign_tag(other, "Misty", T0), Err(TagError::KeyIdTaken));
    }

    #[test]
    fn job_panic_fails_only_that_job() {
        let s = store();
        #[allow(clippy::panic)]
        let r = s.call(|_| -> u32 { panic!("job failed on purpose") });
        assert!(matches!(r, Err(crate::store::StoreError::Failed)));
        // The writer survives and keeps serving.
        assert_eq!(s.call(|_| 7).unwrap(), 7);
        assert!(s.assign_tag(key(1), "Ash", T0).is_ok());
    }

    #[test]
    fn store_checks_schema_version_and_exposes_limits() {
        let dir = std::env::temp_dir().join(format!("skypc-schema-unit-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let p = dir.join("s.sqlite");
        let _ = std::fs::remove_file(&p);
        let clock = Arc::new(TestClock::new(T0));
        let cfg = Config { tag_quarantine_days: 90, ..Config::default() };
        let s = Store::open_configured(&p, clock.clone() as Arc<dyn Clock>, &cfg).unwrap();
        assert_eq!(s.limits(), crate::store::StoreLimits::from_config(&cfg).unwrap());
        assert_ne!(s.limits(), crate::store::StoreLimits::from_config(&Config::default()).unwrap());
        drop(s);
        // Reopening the current version works; a newer schema is refused.
        assert!(Store::open(&p, clock.clone() as Arc<dyn Clock>).is_ok());
        // A version 1 file (without the cooldown tables) is upgraded in place.
        let c = rusqlite::Connection::open(&p).unwrap();
        c.execute_batch(
            "DROP TABLE request_cooldowns; DROP TABLE request_daily; DROP TABLE presence_hidden; PRAGMA user_version = 1;",
        )
        .unwrap();
        drop(c);
        let s = Store::open(&p, clock.clone() as Arc<dyn Clock>).unwrap();
        drop(s);
        let c = rusqlite::Connection::open(&p).unwrap();
        let v: i64 = c
            .pragma_query_value(None, "user_version", |r| r.get(0))
            .unwrap();
        assert_eq!(v, 6);
        c.query_row("SELECT COUNT(*) FROM request_daily", [], |r| {
            r.get::<_, i64>(0)
        })
        .unwrap();
        c.query_row("SELECT COUNT(*) FROM presence_hidden", [], |r| {
            r.get::<_, i64>(0)
        })
        .unwrap();
        c.pragma_update(None, "user_version", 7).unwrap();
        drop(c);
        assert!(matches!(
            Store::open(&p, clock as Arc<dyn Clock>),
            Err(crate::store::StoreError::Schema(7))
        ));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn created_ms_recorded() {
        let s = store();
        s.assign_tag(key(1), "Ash", T0 + 5).unwrap();
        let acc = s.account(key(1)).unwrap().unwrap();
        assert_eq!(acc.created_ms, T0 + 5);
        assert_eq!(acc.tag().name, "Ash");
    }
}
