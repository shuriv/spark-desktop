//! Subsystem 3 - SIMD-friendly URL/watermark sanitizer + revision diffs
//! (spec §4.1.3). Mirrors the exact semantics of
//! spark/features/spark_url_sanitizer.cpp in the C++ Spark subsystem.

use aho_corasick::AhoCorasick;
use similar::{ChangeTag, TextDiff};
use std::sync::OnceLock;

// Tracking-parameter patterns (case-insensitive matching is achieved by
// lowercasing the key before the automaton runs). `utm_` matches by prefix;
// the six click identifiers match exactly - identical to IsTrackingParam().
const TRACKING_PATTERNS: [&str; 7] =
    ["utm_", "fbclid", "gclid", "igsh", "si", "spm", "yclid"];

fn tracking_automaton() -> &'static AhoCorasick {
    static AC: OnceLock<AhoCorasick> = OnceLock::new();
    AC.get_or_init(|| {
        AhoCorasick::new(TRACKING_PATTERNS).expect("valid tracking patterns")
    })
}

/// Minimal ASCII percent-decoding of a query-string key (the C++ code uses
/// QUrl::fromPercentEncoding before comparing keys).
fn percent_decode_ascii(s: &str) -> String {
    let bytes = s.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0usize;
    while i < bytes.len() {
        if bytes[i] == b'%' && i + 2 < bytes.len() {
            let hi = (bytes[i + 1] as char).to_digit(16);
            let lo = (bytes[i + 2] as char).to_digit(16);
            if let (Some(h), Some(l)) = (hi, lo) {
                out.push(((h << 4) | l) as u8);
                i += 3;
                continue;
            }
        }
        out.push(bytes[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// Case-insensitive tracking-parameter classifier. Uses one Aho-Corasick
/// automaton over the seven patterns: `utm_` at offset 0 is a prefix match,
/// the other six must span the whole key to be an exact match.
fn is_tracking_param(raw_key: &str) -> bool {
    let key = percent_decode_ascii(raw_key).to_lowercase();
    let ac = tracking_automaton();
    for m in ac.find_iter(key.as_str()) {
        if m.start() != 0 {
            continue;
        }
        let matched = &key[m.start()..m.end()];
        if matched == "utm_" || m.end() == key.len() {
            return true;
        }
    }
    false
}

/// The invisible / zero-width code points. This is the full C++ IsZeroWidth()
/// set, which includes the five mandatory ones (U+200B/200C/200D/2060/FEFF)
/// plus LRM/RLM, invisible operators and the soft hyphen so that Telegram's
/// zero-width watermark channel is scrubbed without touching visible text.
fn is_zero_width(c: char) -> bool {
    matches!(
        c,
        '\u{200B}' | '\u{200C}' | '\u{200D}' | '\u{200E}' | '\u{200F}'
            | '\u{2060}' | '\u{2061}' | '\u{2062}' | '\u{2063}' | '\u{2064}'
            | '\u{FEFF}' | '\u{00AD}'
    )
}

/// Strip invisible watermark characters (Spark::stripZeroWidthWatermarks).
pub fn strip_watermarks(text: &str) -> String {
    text.chars().filter(|&c| !is_zero_width(c)).collect()
}

fn region_matches_ci(chars: &[char], at: usize, needle: &str) -> bool {
    let n: Vec<char> = needle.chars().collect();
    if at + n.len() > chars.len() {
        return false;
    }
    n.iter()
        .enumerate()
        .all(|(j, &nc)| chars[at + j].eq_ignore_ascii_case(&nc))
}

/// FindUrlStart: next URL token start at/after `from`, skipping matches
/// embedded inside an alphanumeric word.
fn find_url_start(chars: &[char], from: usize) -> Option<usize> {
    let size = chars.len();
    let mut i = from;
    while i < size {
        let c = chars[i];
        if c != 'h' && c != 'H' && c != 'w' && c != 'W' {
            i += 1;
            continue;
        }
        if i > 0 && chars[i - 1].is_alphanumeric() {
            i += 1;
            continue;
        }
        if size - i >= 8 && region_matches_ci(chars, i, "https://") {
            return Some(i);
        }
        if size - i >= 7 && region_matches_ci(chars, i, "http://") {
            return Some(i);
        }
        if size - i >= 4 && region_matches_ci(chars, i, "www.") {
            return Some(i);
        }
        i += 1;
    }
    None
}

fn is_trailing(c: char) -> bool {
    matches!(
        c,
        ')' | ']' | '}' | ',' | ';' | '!' | '?' | '"' | '\''
    )
}

/// UrlEnd: next whitespace, with trailing prose punctuation trimmed (leaving
/// '.' and ':' intact so domains/ports are not damaged).
fn url_end(chars: &[char], start: usize) -> usize {
    let mut end = start;
    while end < chars.len() && !chars[end].is_whitespace() {
        end += 1;
    }
    while end > start && is_trailing(chars[end - 1]) {
        end -= 1;
    }
    end
}

/// Rewrite a single URL token's query string byte-for-byte (preserving the
/// original scheme/host/percent-encoding), exactly like SanitizeToken().
fn sanitize_token(token: &str) -> String {
    let Some(q) = token.find('?') else {
        return token.to_string();
    };
    let frag = token[q + 1..].find('#').map(|f| q + 1 + f);
    let query_end = frag.unwrap_or(token.len());
    let query = &token[q + 1..query_end];
    let fragment = frag.map(|f| &token[f..]).unwrap_or("");

    let kept: Vec<&str> = query
        .split('&')
        .filter(|pair| !pair.is_empty())
        .filter(|pair| {
            let key = pair.split('=').next().unwrap_or(pair);
            !is_tracking_param(key)
        })
        .collect();

    if kept.is_empty() {
        // Drop the now-empty '?' but keep any fragment.
        format!("{}{}", &token[..q], fragment)
    } else {
        format!("{}{}{}", &token[..q + 1], kept.join("&"), fragment)
    }
}

/// Spark::sanitizeUrlText: strip watermarks first, then rewrite tracking
/// parameters in every embedded URL token.
pub fn sanitize_url_text(text: &str) -> String {
    let stripped = strip_watermarks(text);
    let chars: Vec<char> = stripped.chars().collect();
    let mut out = String::with_capacity(stripped.len());
    let mut pos = 0usize;
    while pos < chars.len() {
        match find_url_start(&chars, pos) {
            None => {
                out.extend(chars[pos..].iter().copied());
                break;
            }
            Some(start) => {
                out.extend(chars[pos..start].iter().copied());
                let end = url_end(&chars, start);
                let token: String = chars[start..end].iter().collect();
                out.push_str(&sanitize_token(&token));
                pos = end;
            }
        }
    }
    out
}

// -------------------------------------------------------------------------
// Revision diffs: `similar` word-level and grapheme-level Myers diffs.
// -------------------------------------------------------------------------
#[derive(Clone, Debug)]
pub struct DiffLine {
    /// 0 = Equal, 1 = Delete, 2 = Insert.
    pub tag: i8,
    pub text: String,
}

fn change_tag(tag: ChangeTag) -> i8 {
    match tag {
        ChangeTag::Equal => 0,
        ChangeTag::Delete => 1,
        ChangeTag::Insert => 2,
    }
}

/// Word-level Myers diff (used by diff_revisions).
pub fn diff_words(old: &str, new: &str) -> Vec<DiffLine> {
    let diff = TextDiff::from_words(old, new);
    diff.iter_all_changes()
        .map(|change| DiffLine {
            tag: change_tag(change.tag()),
            text: change.value().to_string(),
        })
        .collect()
}

/// Grapheme-level Myers diff (finer granularity for CJK/emoji revisions).
///
/// `similar` 2.x exposes from_words/from_chars/from_lines but no
/// from_graphemes, so we segment explicitly with unicode-segmentation and
/// feed the grapheme slices to `TextDiff::from_slices`. This keeps emoji ZWJ
/// sequences and combining marks as single diff units, which is the whole
/// point of a grapheme-level diff.
pub fn diff_graphemes(old: &str, new: &str) -> Vec<DiffLine> {
    use unicode_segmentation::UnicodeSegmentation;

    let old_graphemes: Vec<&str> = old.graphemes(true).collect();
    let new_graphemes: Vec<&str> = new.graphemes(true).collect();
    let diff = TextDiff::from_slices(&old_graphemes, &new_graphemes);
    diff.iter_all_changes()
        .map(|change| DiffLine {
            tag: change_tag(change.tag()),
            text: change.value().to_string(),
        })
        .collect()
}

// -------------------------------------------------------------------------
// Unit tests. Every test pins observable behaviour of the sanitizer: query
// rewriting, watermark stripping and the two Myers diff granularities.
// -------------------------------------------------------------------------
#[cfg(test)]
mod tests {
    use super::*;

    const UTM: &str = "utm_";
    const ZWSP: char = '\u{200B}';
    const ZWNJ: char = '\u{200C}';
    const ZWJ: char = '\u{200D}';
    const WJ: char = '\u{2060}';
    const BOM: char = '\u{FEFF}';
    const LRM: char = '\u{200E}';
    const RLM: char = '\u{200F}';
    const SOFT_HYPHEN: char = '\u{00AD}';
    const INVISIBLE_OPERATOR: char = '\u{2063}';

    fn has_control_char(text: &str) -> bool {
        text.chars().any(|c| c.is_control() && c != '\n' && c != '\t')
    }

    // ---- tracking-parameter classification ------------------------------

    #[test]
    fn utm_prefix_matches_only_at_offset_zero() {
        assert!(is_tracking_param("utm_source"));
        assert!(is_tracking_param("utm_medium"));
        assert!(is_tracking_param("utm_campaign"));
        // The bare prefix is itself a "prefix match" and is dropped.
        assert!(is_tracking_param(UTM));
        // `utm_` only counts at offset 0, so a key that merely contains it is
        // a legitimate parameter and must survive.
        assert!(!is_tracking_param("my_utm_source"));
        assert!(!is_tracking_param("xutm_campaign"));
    }

    #[test]
    fn click_identifiers_require_an_exact_whole_key_match() {
        for exact in ["fbclid", "gclid", "igsh", "si", "spm", "yclid"] {
            assert!(is_tracking_param(exact), "{exact} must be stripped");
            assert!(
                !is_tracking_param(&format!("{exact}_extra")),
                "{exact} must not be treated as a prefix"
            );
            assert!(
                !is_tracking_param(&format!("x{exact}")),
                "{exact} must not match mid-key"
            );
        }
        // `si` is the shortest pattern: any longer key is legitimate even
        // though `si` is a prefix of it.
        assert!(!is_tracking_param("sizes"));
        assert!(!is_tracking_param("signal"));
        assert!(!is_tracking_param("sitemap"));
    }

    #[test]
    fn tracking_keys_are_case_insensitive() {
        assert!(is_tracking_param("UTM_SOURCE"));
        assert!(is_tracking_param("Utm_Medium"));
        assert!(is_tracking_param("FBCLID"));
        assert!(is_tracking_param("Gclid"));
        assert!(is_tracking_param("SI"));
        assert!(is_tracking_param("YCLID"));
        // Case folding must not turn a legitimate key into a tracking one.
        assert!(!is_tracking_param("Size"));
        assert!(!is_tracking_param("MY_UTM_SOURCE"));
    }

    #[test]
    fn percent_encoded_tracking_keys_are_decoded_before_matching() {
        assert_eq!(percent_decode_ascii("utm%5Fsource"), "utm_source");
        assert!(is_tracking_param("utm%5Fsource"));
        assert!(is_tracking_param("%66bclid")); // 'f'
        assert!(is_tracking_param("gcl%69d")); // 'i'
        assert!(is_tracking_param("%75tm_source")); // 'u'
        assert!(is_tracking_param("utm%5fsource"));
        // Malformed/truncated escapes must not panic and must not match.
        assert!(!is_tracking_param("%zz"));
        assert!(!is_tracking_param("utm%5"));
        assert!(!is_tracking_param("%"));
        assert_eq!(percent_decode_ascii("%"), "%");
        // Decoding is applied once, not recursively: a double-encoded key is
        // a different (legitimate) key.
        assert!(!is_tracking_param("%2566bclid"));
    }

    // ---- query rewriting -------------------------------------------------

    #[test]
    fn strips_tracking_keys_and_preserves_legitimate_ones() {
        assert_eq!(
            sanitize_url_text("https://ex.com/p?utm_source=nl&id=7&utm_medium=mail&q=buy"),
            "https://ex.com/p?id=7&q=buy"
        );
        assert_eq!(
            sanitize_url_text("https://ex.com/p?fbclid=ab&si=xy&gclid=cd&keep=1"),
            "https://ex.com/p?keep=1"
        );
        // Legitimate keys that merely resemble the patterns survive intact.
        assert_eq!(
            sanitize_url_text("https://ex.com/?sizes=s,m&signal=on&my_utm_source=x"),
            "https://ex.com/?sizes=s,m&signal=on&my_utm_source=x"
        );
    }

    #[test]
    fn drops_the_question_mark_when_every_query_pair_is_tracking() {
        assert_eq!(
            sanitize_url_text("https://ex.com/article?utm_source=nl&fbclid=ab"),
            "https://ex.com/article"
        );
        assert_eq!(
            sanitize_url_text("https://ex.com/article?si=1"),
            "https://ex.com/article"
        );
    }

    #[test]
    fn fragment_survives_tracking_stripping_and_an_emptied_query() {
        assert_eq!(
            sanitize_url_text("https://ex.com/p?utm_source=nl&q=1#section-2"),
            "https://ex.com/p?q=1#section-2"
        );
        // Fragment kept even when the whole query disappears.
        assert_eq!(
            sanitize_url_text("https://ex.com/p?utm_source=nl&gclid=z#top"),
            "https://ex.com/p#top"
        );
        // A '#' inside the fragment body is literal.
        assert_eq!(
            sanitize_url_text("https://ex.com/p?utm_source=nl#a#b"),
            "https://ex.com/p#a#b"
        );
        // Fragments are not query strings: a tracking-looking key there stays.
        assert_eq!(
            sanitize_url_text("https://ex.com/p#utm_source=nl"),
            "https://ex.com/p#utm_source=nl"
        );
    }

    #[test]
    fn keeps_keyless_pairs_and_empty_pair_separators() {
        // A flag-style key with no '=' still matches, a bare kept token is
        // re-emitted as-is.
        assert_eq!(
            sanitize_url_text("https://ex.com/?utm_source&flag&si"),
            "https://ex.com/?flag"
        );
        // Empty pairs from '&&' are dropped while the kept keys stay ordered.
        assert_eq!(
            sanitize_url_text("https://ex.com/?a=1&&utm_source=x&b=2&"),
            "https://ex.com/?a=1&b=2"
        );
    }

    #[test]
    fn percent_encoded_and_case_insensitive_keys_are_stripped_in_urls() {
        assert_eq!(
            sanitize_url_text("https://ex.com/?utm%5Fsource=x&id=9"),
            "https://ex.com/?id=9"
        );
        assert_eq!(
            sanitize_url_text("https://ex.com/?%66bclid=zz&keep=%20y"),
            "https://ex.com/?keep=%20y"
        );
        assert_eq!(
            sanitize_url_text("https://ex.com/?UTM_SOURCE=a&FBCLID=b&Keep=C"),
            "https://ex.com/?Keep=C"
        );
        // A percent-encoded *value* is never decoded or rewritten.
        assert_eq!(
            sanitize_url_text("https://ex.com/?q=utm_source%3Dx"),
            "https://ex.com/?q=utm_source%3Dx"
        );
    }

    #[test]
    fn sanitizes_every_embedded_url_in_prose() {
        assert_eq!(
            sanitize_url_text(
                "see https://a.example/one?utm_source=x&i=1 and \
                 http://b.example/two?fbclid=y&j=2 plus www.c.example/three?si=z&k=3 end"
            ),
            "see https://a.example/one?i=1 and http://b.example/two?j=2 \
             plus www.c.example/three?k=3 end"
        );
    }

    #[test]
    fn trims_prose_punctuation_but_keeps_dots_and_ports() {
        assert_eq!(
            sanitize_url_text("(https://ex.com/?utm_source=x&id=1),"),
            "(https://ex.com/?id=1),"
        );
        assert_eq!(
            sanitize_url_text("go to https://ex.com:8443/?gclid=z&x=1."),
            "go to https://ex.com:8443/?x=1."
        );
    }

    #[test]
    fn url_segments_are_scheme_and_case_agnostic() {
        assert_eq!(
            sanitize_url_text("HTTPS://EX.COM/P?UTM_SOURCE=a&ID=1"),
            "HTTPS://EX.COM/P?ID=1"
        );
        assert_eq!(
            sanitize_url_text("WWW.Example.COM/Path?Spm=1&Id=2"),
            "WWW.Example.COM/Path?Id=2"
        );
    }

    #[test]
    fn does_not_treat_url_text_glued_into_a_word_as_a_url() {
        let glued = "prefixhttps://ex.com/?utm_source=x";
        assert_eq!(sanitize_url_text(glued), glued);
        let glued_www = "xwww.ex.com/?utm_source=x";
        assert_eq!(sanitize_url_text(glued_www), glued_www);
    }

    #[test]
    fn non_url_text_is_returned_unchanged() {
        for text in [
            "plain text without links",
            "mail me at user@example.com",
            "ratio 1.5 and a?b=c is not a URL",
            "",
            "utm_source=nl",
        ] {
            assert_eq!(sanitize_url_text(text), text, "input {text:?}");
        }
    }

    #[test]
    fn urls_without_a_query_are_untouched() {
        assert_eq!(
            sanitize_url_text("https://ex.com/path?x"),
            "https://ex.com/path?x"
        );
        assert_eq!(sanitize_url_text("https://ex.com/path"), "https://ex.com/path");
        assert_eq!(sanitize_url_text("https://ex.com/"), "https://ex.com/");
    }

    #[test]
    fn adjacency_and_multibyte_text_never_panic() {
        // What must hold for every input: no panic, no control characters, and
        // no zero-width watermark survives (the scrubber runs first).
        let inputs = [
            "ü https://ex.com/?utm_source=x",
            "✅https://ex.com/?utm_source=x",
            "\u{200B}\u{200B}https://ex.com/?utm_source=x\u{200B}",
            "https://ex.com/?utm_source=x\u{200B} tail",
            "😀😀😀",
            "https://",
            "www.",
            "?utm_source=x",
        ];
        for input in inputs {
            let output = sanitize_url_text(input);
            assert!(!has_control_char(&output), "input {input:?}");
            assert!(
                !output.chars().any(is_zero_width),
                "zero-width character survived in {input:?} -> {output:?}"
            );
        }
        // Multibyte text that is NOT a URL is preserved byte-for-byte.
        assert_eq!(sanitize_url_text("😀😀😀"), "😀😀😀");
        assert_eq!(sanitize_url_text("ü"), "ü");
    }

    // ---- zero-width watermark stripping ---------------------------------

    #[test]
    fn strips_the_five_mandatory_zero_width_codepoints() {
        let dirty = format!("He{ZWSP}llo{ZWNJ} {ZWJ}W{WJ}orld{BOM}!");
        assert_eq!(strip_watermarks(&dirty), "Hello World!");
    }

    #[test]
    fn strips_direction_marks_soft_hyphen_and_invisible_operators() {
        let dirty = format!("a{LRM}b{RLM}c{SOFT_HYPHEN}d{INVISIBLE_OPERATOR}e");
        assert_eq!(strip_watermarks(&dirty), "abcde");
        // Every code point in the documented set, one at a time.
        for cp in [
            ZWSP, ZWNJ, ZWJ, LRM, RLM, WJ, BOM, SOFT_HYPHEN, INVISIBLE_OPERATOR,
        ] {
            let text = format!("x{cp}y");
            assert_eq!(strip_watermarks(&text), "xy", "U+{:04X}", cp as u32);
        }
    }

    #[test]
    fn keeps_visible_unicode_combining_marks_and_emoji_intact() {
        // The scrubber is not the identity function: a dirty input really is
        // changed, and only the invisible code points are removed.
        let dirty = format!("e\u{0301}{ZWSP}te\u{0301}");
        assert_eq!(strip_watermarks(&dirty), "e\u{0301}te\u{0301}");
        assert_ne!(strip_watermarks(&dirty), dirty);
        // Combining acute (U+0301) is *not* zero-width: it is real text.
        let combined = "e\u{0301}te\u{0301}";
        assert_eq!(strip_watermarks(combined), combined);
        let cjk = "你好世界";
        assert_eq!(strip_watermarks(cjk), cjk);
        let rtl = "مرحبا";
        assert_eq!(strip_watermarks(rtl), rtl);
        // Plain (non-ZWJ) emoji, including astral and flag clusters, are
        // untouched: none of their code points are in the watermark set.
        let plain_emoji = "\u{1F389} \u{1F1FA}\u{1F1E6}";
        assert_eq!(strip_watermarks(plain_emoji), plain_emoji);
        assert_eq!(strip_watermarks("✅"), "✅");
    }

    /// PINNED BEHAVIOUR (not a bug fix): U+200D ZERO WIDTH JOINER is a member
    /// of the documented watermark set (`IsZeroWidth()` in
    /// spark/features/spark_url_sanitizer.cpp lists 0x200D, and this module
    /// mirrors that set exactly). Because the same character is also the
    /// emoji-sequence glue, a ZWJ emoji is split into its constituent
    /// pictographs when the scrubber runs. That is the existing, C++-identical
    /// contract; this test freezes it so any future change is deliberate and
    /// has to update the C++ tree in lockstep.
    #[test]
    fn zwj_emoji_sequences_are_split_by_the_documented_watermark_set() {
        let joined = "\u{1F468}\u{200D}\u{1F469}\u{200D}\u{1F467}";
        assert_eq!(strip_watermarks(joined), "\u{1F468}\u{1F469}\u{1F467}");
        // The split is exactly "every U+200D removed", nothing else.
        let plain = strip_watermarks(joined);
        assert_eq!(plain.chars().count(), 3);
        assert!(plain.chars().all(|c| c != ZWJ));
        // Half-width ZWJ clusters degrade the same way and are recoverable.
        let half = format!("x{ZWJ}y");
        assert_eq!(strip_watermarks(&half), "xy");
    }

    #[test]
    fn stripping_watermarks_inside_a_url_still_sanitizes_the_query() {
        let dirty = format!("https://ex.com/?utm{ZWSP}_source=x&id=1{BOM}");
        assert_eq!(sanitize_url_text(&dirty), "https://ex.com/?id=1");
    }

    #[test]
    fn watermark_stripping_is_idempotent_on_clean_text() {
        let clean = "nothing to remove here";
        assert_eq!(strip_watermarks(&strip_watermarks(clean)), clean);
        assert_eq!(strip_watermarks(""), "");
        let all_invisible = format!("{ZWSP}{ZWJ}{BOM}");
        assert_eq!(strip_watermarks(&all_invisible), "");
    }

    // ---- grapheme-safe revision diffs ------------------------------------

    /// Rebuild (old, new) from a diff: Equal+Delete is the left text,
    /// Equal+Insert the right text.
    fn round_trip(diff: &[DiffLine]) -> (String, String, usize) {
        let mut left = String::new();
        let mut right = String::new();
        let mut tags = 0usize;
        for line in diff {
            match line.tag {
                0 => {
                    left.push_str(&line.text);
                    right.push_str(&line.text);
                }
                1 => left.push_str(&line.text),
                2 => right.push_str(&line.text),
                other => panic!("unexpected diff tag {other}"),
            }
            tags += 1;
        }
        (left, right, tags)
    }

    fn changed_graphemes(diff: &[DiffLine], tag: i8) -> Vec<String> {
        diff.iter()
            .filter(|line| line.tag == tag)
            .map(|line| line.text.clone())
            .collect()
    }

    /// Concatenation of every run carrying `tag`.
    fn text_with_tag(diff: &[DiffLine], tag: i8) -> String {
        diff.iter()
            .filter(|line| line.tag == tag)
            .map(|line| line.text.as_str())
            .collect()
    }

    #[test]
    fn identical_text_produces_only_equal_runs() {
        // `similar` emits one run per token, so a space-separated text yields
        // several Equal runs rather than one merged run - the invariant that
        // matters is that *nothing* is reported as changed.
        let diff = diff_graphemes("same text", "same text");
        assert!(diff.iter().all(|line| line.tag == 0));
        assert_eq!(text_with_tag(&diff, 0), "same text");
        assert!(changed_graphemes(&diff, 1).is_empty());
        assert!(changed_graphemes(&diff, 2).is_empty());

        let words = diff_words("same text", "same text");
        assert!(!words.is_empty());
        assert!(words.iter().all(|line| line.tag == 0));
        assert_eq!(text_with_tag(&words, 0), "same text");
        let (old, new, _) = round_trip(&words);
        assert_eq!(old, "same text");
        assert_eq!(new, "same text");
    }

    #[test]
    fn grapheme_diff_keeps_combining_sequences_whole() {
        // "e" + combining acute is ONE grapheme. The diff may align "cafe" vs
        // "cafe\u{0301}" as delete("e") + insert("e\u{0301}") - that is a
        // legitimate Myers edit script - but it must never split the fused
        // cluster apart: the combining mark travels with its base letter.
        let diff = diff_graphemes("cafe", "cafe\u{0301}");
        let (old, new, _) = round_trip(&diff);
        assert_eq!(old, "cafe");
        assert_eq!(new, "cafe\u{0301}");
        let inserted = changed_graphemes(&diff, 2);
        assert_eq!(inserted, vec!["e\u{0301}"]);
        assert_eq!(changed_graphemes(&diff, 1), vec!["e"]);
        // The orphan combining mark is never a diff unit on its own.
        for line in &diff {
            assert_ne!(line.text, "\u{0301}", "combining mark was split off");
        }
        // A precomposed/decomposed pair stays intact on both sides.
        let diff = diff_graphemes("e\u{0301}", "\u{00E9}");
        let (old, new, _) = round_trip(&diff);
        assert_eq!(old, "e\u{0301}");
        assert_eq!(new, "\u{00E9}");
        for line in &diff {
            assert_ne!(line.text, "\u{0301}", "combining mark was split off");
        }
    }

    #[test]
    fn grapheme_diff_keeps_emoji_clusters_whole() {
        let family = "👨‍👩‍👧";
        let diff = diff_graphemes("hi 👨‍👩‍👦!", "hi 👨‍👩‍👧!");
        let (old, new, _) = round_trip(&diff);
        assert_eq!(old, "hi 👨‍👩‍👦!");
        assert_eq!(new, "hi 👨‍👩‍👧!");
        assert_eq!(changed_graphemes(&diff, 2), vec![family]);
        assert_eq!(changed_graphemes(&diff, 1), vec!["👨‍👩‍👦"]);
        // Two adjacent emoji are two graphemes, never one run.
        let diff = diff_graphemes("😀😀", "😀😀🎉");
        assert_eq!(changed_graphemes(&diff, 2), vec!["🎉"]);
        assert!(changed_graphemes(&diff, 1).is_empty());
        // A flag is a two-codepoint grapheme and must not be split either.
        let diff = diff_graphemes("🇺🇦", "🇩🇪");
        assert_eq!(changed_graphemes(&diff, 1), vec!["🇺🇦"]);
        assert_eq!(changed_graphemes(&diff, 2), vec!["🇩🇪"]);
    }

    #[test]
    fn grapheme_diff_round_trips_cjk_and_mixed_edits() {
        let cases = [
            ("你好世界", "你好，世界"),
            ("hello world", "hello brave world"),
            ("", "typed from nothing"),
            ("deleted entirely", ""),
            ("a😀b", "a😀c"),
            ("مرحبا", "مرحبا بك"),
        ];
        for (old, new) in cases {
            let diff = diff_graphemes(old, new);
            let (got_old, got_new, tags) = round_trip(&diff);
            assert_eq!(got_old, old, "left side of {old:?} -> {new:?}");
            assert_eq!(got_new, new, "right side of {old:?} -> {new:?}");
            assert!(tags >= 1, "a diff always has at least one run");
            // Pure insertions and pure deletions contain no Equal runs.
            if old.is_empty() {
                assert!(diff.iter().all(|l| l.tag == 2));
            }
            if new.is_empty() {
                assert!(diff.iter().all(|l| l.tag == 1));
            }
        }
    }

    #[test]
    fn word_diff_reports_word_level_edits() {
        let diff = diff_words("the quick brown fox", "the quick red fox");
        let (old, new, _) = round_trip(&diff);
        assert_eq!(old, "the quick brown fox");
        assert_eq!(new, "the quick red fox");
        assert!(
            changed_graphemes(&diff, 1).iter().any(|s| s.contains("brown")),
            "word diff must report the removed word"
        );
        assert!(
            changed_graphemes(&diff, 2).iter().any(|s| s.contains("red")),
            "word diff must report the added word"
        );
    }

    #[test]
    fn diff_tags_are_limited_to_the_documented_encoding() {
        // Tag encoding is 0=Equal, 1=Delete, 2=Insert. Pin it with a diff that
        // must contain all three so a constant-tag implementation cannot pass.
        let diff = diff_graphemes("abc", "axc");
        let tags: Vec<i8> = diff.iter().map(|line| line.tag).collect();
        assert!(tags.contains(&0), "no Equal run in {tags:?}");
        assert!(tags.contains(&1), "no Delete run in {tags:?}");
        assert!(tags.contains(&2), "no Insert run in {tags:?}");
        assert_eq!(changed_graphemes(&diff, 1), vec!["b"]);
        assert_eq!(changed_graphemes(&diff, 2), vec!["x"]);
        // Word diffs use the same encoding.
        let words = diff_words("one two", "one three");
        assert!(words.iter().any(|l| l.tag == 0));
        assert!(words.iter().any(|l| l.tag != 0));
        for line in diff.iter().chain(words.iter()) {
            assert!(line.tag == 0 || line.tag == 1 || line.tag == 2, "tag {}", line.tag);
        }
    }

    #[test]
    fn watermark_only_revision_diffs_as_insertions_then_equal_once_stripped() {
        // The pathological Telegram case: a message whose text differs only by
        // an invisible watermark. Raw, the grapheme diff reports a pure
        // insertion of the two invisible code points; after stripping the text
        // is byte-identical and the diff collapses to one Equal run, which is
        // exactly why the edit-history path strips before diffing.
        let revision = format!("original message{ZWSP}{BOM}");
        let diff = diff_graphemes("original message", &revision);
        assert_eq!(changed_graphemes(&diff, 2), vec!["\u{200B}", "\u{FEFF}"]);
        assert!(changed_graphemes(&diff, 1).is_empty());

        // `round_trip` rebuilds the untouched texts: the right-hand side keeps
        // the invisible characters, so it equals the raw revision, not the
        // stripped one.
        let (old, new, _) = round_trip(&diff);
        assert_eq!(old, "original message");
        assert_eq!(new, revision);
        assert_ne!(new, *strip_watermarks(&revision));

        // Stripping is what makes the two revisions identical: the grapheme
        // diff then reports every grapheme as Equal and no change at all.
        let clean = strip_watermarks(&revision);
        assert_eq!(clean, "original message");
        let diff = diff_graphemes("original message", &clean);
        assert!(diff.iter().all(|line| line.tag == 0));
        assert_eq!(text_with_tag(&diff, 0), "original message");
        assert!(changed_graphemes(&diff, 1).is_empty());
        assert!(changed_graphemes(&diff, 2).is_empty());
    }
}
