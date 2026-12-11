//! Names and tags.
//!
//! A tag is `display#NNNN`: a display name (1 to 10 characters, defaulting to the hero's name)
//! and a number 1000 to 9999 fixed at registration. Names are restricted to the game's own name
//! characters per region and normalised (NFKC, outer spaces trimmed) before anything else.
//!
//! Look-alikes: two names are the *same name* when their [`skeleton`] is equal (case folded,
//! `0`/`o`, `1`/`l`/`i`, `5`/`s`, `2`/`z`, `8`/`b`, `rn`/`m`, `vv`/`w`). Numbers are unique per
//! skeleton, so `Ash#1234` and `A5H#1234` can never both exist; each tag keeps its own
//! spelling. Characters outside the allowed set (Cyrillic or Greek look-alikes, zero-width and
//! control characters, `#`) are refused outright.
//!
//! **Character set:** every region currently allows ASCII letters, digits, single inner spaces
//! and `.`, `-`, `'` only. The game's own Western set also has accented letters, and the JP set
//! has kana; both are a TODO (accents need a skeleton that folds them to their base letter,
//! kana need kana-specific look-alike rules) and are refused until then.
use unicode_normalization::UnicodeNormalization;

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
}

impl std::fmt::Display for NameError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::Empty => "empty name",
            Self::TooLong => "name too long",
            Self::BadChar => "character not allowed",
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
    match region {
        // TODO: accented letters (EU/US game set) and kana (JP) with their own look-alike rules.
        Region::Eu | Region::Us | Region::Jp => {
            c.is_ascii_alphanumeric() || matches!(c, ' ' | '.' | '-' | '\'')
        }
    }
}

/// The comparison key of a (normalised) name: names with the same skeleton are the same name.
#[must_use]
pub fn skeleton(name: &str) -> String {
    let folded: String = name
        .chars()
        .map(|c| match c.to_ascii_lowercase() {
            '0' => 'o',
            '1' | 'l' => 'i',
            '5' => 's',
            '2' => 'z',
            '8' => 'b',
            other => other,
        })
        .collect();
    folded.replace("rn", "m").replace("vv", "w")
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
        store_with(&Config::default())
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
    fn look_alike_name_rejected() {
        let us = Region::Us;
        // Characters outside the game's set (Cyrillic A, Greek O, zero-width space) are refused.
        assert_eq!(normalise_name("\u{410}sh", us), Err(NameError::BadChar));
        assert_eq!(normalise_name("Br\u{39f}ck", us), Err(NameError::BadChar));
        assert_eq!(normalise_name("A\u{200b}sh", us), Err(NameError::BadChar));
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
        // Invalid names never reach the table.
        assert_eq!(s.assign_tag(key(5), "\u{410}sh", T0), Err(TagError::Invalid));
        assert_eq!(s.assign_tag(key(5), " Ash", T0), Err(TagError::Invalid));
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
    fn created_ms_recorded() {
        let s = store();
        s.assign_tag(key(1), "Ash", T0 + 5).unwrap();
        let acc = s.account(key(1)).unwrap().unwrap();
        assert_eq!(acc.created_ms, T0 + 5);
        assert_eq!(acc.tag().name, "Ash");
    }
}
