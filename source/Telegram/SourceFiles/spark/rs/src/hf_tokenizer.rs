use serde::Serialize;

#[derive(Serialize, Debug, PartialEq, Eq)]
pub struct Tokenized {
    pub input_ids: Vec<i64>,
    pub attention_mask: Vec<i64>,
    pub token_type_ids: Vec<i64>,
}

#[cfg(feature = "hf-tokenizer")]
pub fn encode(path: &str, text: &str, max_length: usize) -> Result<Tokenized, &'static str> {
    use std::path::PathBuf;
    use std::sync::{Mutex, OnceLock};
    use std::time::SystemTime;
    use tokenizers::{Tokenizer, TruncationParams};

    struct Cached {
        path: PathBuf,
        modified: Option<SystemTime>,
        bytes: u64,
        tokenizer: Tokenizer,
    }
    static CACHE: OnceLock<Mutex<Option<Cached>>> = OnceLock::new();

    if !(2..=512).contains(&max_length) || text.len() > 256 * 1024 {
        return Err("tokenizer input exceeds the supported bounds");
    }
    let path = std::fs::canonicalize(path).map_err(|_| "tokenizer file is missing")?;
    let metadata = std::fs::metadata(&path).map_err(|_| "tokenizer file is unreadable")?;
    if !metadata.is_file() || metadata.len() > 64 * 1024 * 1024 {
        return Err("tokenizer file exceeds the supported bounds");
    }
    let modified = metadata.modified().ok();
    let mut cache = CACHE.get_or_init(|| Mutex::new(None)).lock()
        .map_err(|_| "tokenizer cache is unavailable")?;
    let reload = cache.as_ref().is_none_or(|value|
        value.path != path || value.modified != modified || value.bytes != metadata.len());
    if reload {
        let tokenizer = Tokenizer::from_file(&path).map_err(|_| "tokenizer format is invalid")?;
        *cache = Some(Cached { path, modified, bytes: metadata.len(), tokenizer });
    }
    let cached = cache.as_mut().ok_or("tokenizer is unavailable")?;
    cached.tokenizer.with_padding(None);
    cached.tokenizer.with_truncation(Some(TruncationParams {
        max_length,
        ..Default::default()
    })).map_err(|_| "tokenizer truncation contract is invalid")?;
    let encoding = cached.tokenizer.encode(text, true).map_err(|_| "tokenization failed")?;
    Ok(Tokenized {
        input_ids: encoding.get_ids().iter().map(|&value| i64::from(value)).collect(),
        attention_mask: encoding.get_attention_mask().iter().map(|&value| i64::from(value)).collect(),
        token_type_ids: encoding.get_type_ids().iter().map(|&value| i64::from(value)).collect(),
    })
}

#[cfg(not(feature = "hf-tokenizer"))]
pub fn encode(_path: &str, _text: &str, _max_length: usize) -> Result<Tokenized, &'static str> {
    Err("native HuggingFace tokenizer is not enabled")
}

#[cfg(all(test, feature = "hf-tokenizer"))]
mod tests {
    use super::*;

    fn fixture() -> std::path::PathBuf {
        let path = std::env::temp_dir().join(format!("spark-hf-tokenizer-{}-{}.json", std::process::id(), rand::random::<u64>()));
        let json = r#"{"version":"1.0","truncation":null,"padding":null,"added_tokens":[],"normalizer":null,"pre_tokenizer":{"type":"Whitespace"},"post_processor":null,"decoder":null,"model":{"type":"WordLevel","vocab":{"[UNK]":0,"hello":1,"world":2},"unk_token":"[UNK]"}}"#;
        std::fs::write(&path, json).unwrap();
        path
    }

    #[test]
    fn uses_the_pinned_vocabulary_without_hash_ids() {
        let path = fixture();
        let a = encode(path.to_str().unwrap(), "hello world", 512).unwrap();
        let b = encode(path.to_str().unwrap(), "hello world", 512).unwrap();
        assert_eq!(a, b);
        assert_eq!(a.input_ids, [1, 2]);
        assert_eq!(a.attention_mask, [1, 1]);
        assert_eq!(a.token_type_ids, [0, 0]);
        assert_eq!(encode(path.to_str().unwrap(), "unseen", 512).unwrap().input_ids, [0]);
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn missing_tokenizer_and_invalid_bounds_fail_closed() {
        assert!(encode("missing-tokenizer.json", "hello", 512).is_err());
        assert!(encode("missing-tokenizer.json", "hello", 0).is_err());
        assert!(encode("missing-tokenizer.json", "hello", 513).is_err());
    }

    #[test]
    fn truncation_is_bounded() {
        let path = fixture();
        assert_eq!(encode(path.to_str().unwrap(), "hello world hello world", 2).unwrap().input_ids, [1, 2]);
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    #[ignore = "requires the SHA-verified multilingual-e5 tokenizer fixture"]
    fn actual_multilingual_e5_contract() {
        let path = std::env::var("SPARK_TEST_TOKENIZER").expect("explicit tokenizer fixture path required");
        for text in ["query: Hello world", "passage: Привет, мир!", "query: 日本語のテキスト"] {
            let encoded = encode(&path, text, 512).unwrap();
            assert_eq!(encoded.input_ids.first(), Some(&0));
            assert_eq!(encoded.input_ids.last(), Some(&2));
            assert_eq!(encoded.input_ids.len(), encoded.attention_mask.len());
            assert_eq!(encoded.input_ids.len(), encoded.token_type_ids.len());
            assert!(encoded.input_ids.len() > 3);
            assert!(encoded.input_ids.iter().all(|&id| (0..250002).contains(&id)));
            assert!(!encoded.input_ids.contains(&3));
            assert!(encoded.attention_mask.iter().all(|&mask| mask == 1));
        }
    }
}
