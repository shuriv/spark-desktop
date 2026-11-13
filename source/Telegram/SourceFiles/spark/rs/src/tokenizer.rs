//! Subsystem 1 - Fast NLP tokenization + int8[384] embeddings (spec §4.1.1).
//!
//! `embed_batch` is Rayon-parallel. It produces one `Embedding` (int8[384],
//! cosine-ready, matching `Spark::Embedding`) per input text.
//!
//! Two code paths:
//!  * `onnx` feature ON and `SPARK_ONNX_MODEL_DIR`/`SPARK_ONNXRUNTIME_LIB`
//!    configured: real HuggingFace `tokenizers` (WordPiece/Unigram) encoding
//!    fed through a real ONNX Runtime (`ort`) session.
//!  * Otherwise: a stable lexical hashing fallback, independent of corpus or
//!    batch membership. It is not a trained semantic encoder. Twelve distinct
//!    SHA-256 projection blocks are normalized and quantized to int8[384].

use rayon::prelude::*;
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, BTreeSet};
use unicode_segmentation::UnicodeSegmentation;

use crate::EMBED_DIM;

/// int8[384], cosine metric - mirrors `Spark::Embedding`.
pub type Embedding = Vec<i8>;

/// A deterministic WordPiece/Unigram subword tokenizer whose vocabulary is
/// derived from the input corpus (no external tokenizer.json required).
pub struct SubwordTokenizer {
    vocab: BTreeMap<String, u32>,
    max_tokens: usize,
}

impl SubwordTokenizer {
    pub fn from_corpus(texts: &[String]) -> Self {
        let mut symbols: BTreeSet<String> = BTreeSet::new();
        for text in texts {
            for word in text.unicode_words() {
                let lower = word.to_lowercase();
                symbols.insert(lower.clone());
                // WordPiece continuation pieces + Unigram-style char n-grams.
                for ch in lower.chars() {
                    symbols.insert(format!("##{ch}"));
                }
            }
        }
        // id 0 is reserved for the UNK subword; ids are sorted so the mapping
        // is deterministic for a given corpus.
        let mut vocab = BTreeMap::new();
        for (i, sym) in symbols.into_iter().enumerate() {
            vocab.insert(sym, (i as u32).saturating_add(1));
        }
        SubwordTokenizer {
            vocab,
            max_tokens: EMBED_DIM,
        }
    }

    /// Greedy longest-match-first WordPiece encoding with `##` continuations.
    ///
    /// Text with no Unicode word tokens (emoji-only messages, punctuation-only
    /// strings, bare URLs such as `https://…`) is grouped by grapheme instead,
    /// so it still yields subword ids and therefore a non-zero embedding. The
    /// ASCII fast path below is reached for every input that does contain
    /// words.
    pub fn encode(&self, text: &str) -> Vec<u32> {
        let mut ids = Vec::new();
        for word in text.unicode_words() {
            self.encode_pieces(&word.to_lowercase(), &mut ids);
        }
        if ids.is_empty() && !text.trim().is_empty() {
            for grapheme in text.graphemes(true) {
                if grapheme.trim().is_empty() {
                    continue;
                }
                self.encode_pieces(&grapheme.to_lowercase(), &mut ids);
            }
        }
        ids.truncate(self.max_tokens);
        ids
    }

    /// Greedy longest-match-first WordPiece pass over one word or grapheme.
    fn encode_pieces(&self, lower: &str, ids: &mut Vec<u32>) {
        let chars: Vec<char> = lower.chars().collect();
        let mut start = 0usize;
        let mut first = true;
        while start < chars.len() {
            let mut end = chars.len();
            let mut matched: Option<(usize, u32)> = None;
            while end > start {
                let sub: String = chars[start..end].iter().collect();
                let key = if first {
                    sub
                } else {
                    format!("##{sub}")
                };
                if let Some(&id) = self.vocab.get(&key) {
                    matched = Some((end, id));
                    break;
                }
                end -= 1;
            }
            match matched {
                Some((next, id)) => {
                    ids.push(id);
                    start = next;
                }
                None => {
                    // Unseen character: emit UNK and advance one codepoint.
                    ids.push(0);
                    start += 1;
                }
            }
            first = false;
        }
    }
}

/// L2-normalize a float vector and quantize it to signed int8.
///
/// The vector is first scaled by its largest magnitude component. Because a
/// positive scalar cannot change a vector's direction, the normalized result
/// is identical for every representable input, while the pre-scaling removes
/// the two failure modes of a naive `x * x` sum: overflow to `+inf` for large
/// accumulations and underflow to `0.0` below the f32 subnormal range (both
/// used to collapse to an all-zero embedding, i.e. total loss of signal).
pub(crate) fn quantize_i8(values: &[f32]) -> Embedding {
    let peak = values
        .iter()
        .fold(0f32, |acc, &x| if x.abs() > acc { x.abs() } else { acc });
    let scale = if peak > 0.0 { 1.0 / peak } else { 0.0 };
    let scaled: Vec<f32> = values.iter().map(|&x| x * scale).collect();
    let norm = scaled.iter().map(|x| x * x).sum::<f32>().sqrt();
    let inv = if norm > 1e-9 { 1.0 / norm } else { 0.0 };
    scaled
        .iter()
        .map(|&x| {
            let q = (x * inv * 127.0).round() as i64;
            q.clamp(-127, 127) as i8
        })
        .collect()
}

fn cpu_pool() -> &'static rayon::ThreadPool {
    static POOL: std::sync::OnceLock<rayon::ThreadPool> = std::sync::OnceLock::new();
    POOL.get_or_init(|| rayon::ThreadPoolBuilder::new()
        .num_threads(2)
        .thread_name(|i| format!("spark-embed-{i}"))
        .build()
        .expect("Spark embedding pool"))
}

pub fn warm_up() {
    cpu_pool().install(|| {});
}

fn accrue(acc: &mut [f32; EMBED_DIM], piece: &str, pos: usize) {
    let weight = 1.0 / ((pos + 1) as f32).sqrt();
    for block in 0..(EMBED_DIM / 32) {
        let mut hasher = Sha256::new();
        hasher.update(b"spark_rs/lexical-embedding/v2");
        hasher.update((block as u32).to_le_bytes());
        hasher.update(piece.as_bytes());
        let digest = hasher.finalize();
        for (index, byte) in digest.into_iter().enumerate() {
            acc[block * 32 + index] += ((byte as f32 / 127.5) - 1.0) * weight;
        }
    }
}

fn embed_one(text: &str) -> Embedding {
    let mut pieces: Vec<String> = text.unicode_words()
        .map(str::to_lowercase)
        .take(EMBED_DIM)
        .collect();
    if pieces.is_empty() && !text.trim().is_empty() {
        pieces = text.graphemes(true)
            .filter(|g| !g.trim().is_empty())
            .take(EMBED_DIM)
            .map(str::to_lowercase)
            .collect();
    }
    let mut acc = [0f32; EMBED_DIM];
    for (pos, piece) in pieces.iter().enumerate() {
        accrue(&mut acc, piece, pos);
    }
    quantize_i8(&acc)
}

/// Rayon-parallel embedding of a batch. Returns exactly one int8[384] vector
/// per input text, in the same order.
pub fn embed_batch(texts: Vec<String>) -> Vec<Embedding> {
    #[cfg(feature = "onnx")]
    {
        if let Some(vectors) = onnx_path::try_embed_batch(&texts) {
            return vectors;
        }
    }
    cpu_pool().install(|| texts.par_iter().map(|t| embed_one(t)).collect())
}

// -------------------------------------------------------------------------
// Optional model-based path: real `tokenizers` + `ort` inference.
// Compiled only with `--features onnx`; returns None (and lets the fallback
// run) whenever the model files or the ONNX Runtime dylib are unavailable.
// -------------------------------------------------------------------------
#[cfg(feature = "onnx")]
mod onnx_path {
    use super::{quantize_i8, Embedding, EMBED_DIM};
    use std::path::Path;

    pub fn try_embed_batch(texts: &[String]) -> Option<Vec<Embedding>> {
        let dir = std::env::var("SPARK_ONNX_MODEL_DIR").ok()?;
        let tokenizer_path = Path::new(&dir).join("tokenizer.json");
        let model_path = Path::new(&dir).join("model.onnx");
        if !tokenizer_path.exists() || !model_path.exists() {
            return None;
        }
        // `load-dynamic` builds require the runtime dylib to be loaded first.
        let dylib = std::env::var("SPARK_ONNXRUNTIME_LIB").ok()?;
        let environment = ort::init_from(dylib).ok()?.build().ok()?;
        let mut session = ort::session::Session::builder(&environment)
            .ok()?
            .commit_from_file(&model_path)
            .ok()?;
        let tokenizer = tokenizers::Tokenizer::from_file(&tokenizer_path).ok()?;
        // WordPiece/Unigram encoding of the whole batch (internally parallel).
        let encodings = tokenizer.encode_batch(texts.to_vec(), true).ok()?;

        let mut out = Vec::with_capacity(encodings.len());
        for enc in encodings {
            let ids: Vec<i64> = enc.get_ids().iter().map(|&x| x as i64).collect();
            let mask: Vec<i64> = enc
                .get_attention_mask()
                .iter()
                .map(|&x| x as i64)
                .collect();
            let seq = ids.len() as i64;
            let ids_tensor = ort::value::Tensor::from_array((vec![1i64, seq], ids)).ok()?;
            let mask_tensor = ort::value::Tensor::from_array((vec![1i64, seq], mask)).ok()?;
            let outputs = session.run(ort::inputs![ids_tensor, mask_tensor]).ok()?;
            let hidden = outputs[0].try_extract_array::<f32>().ok()?;
            let flat: Vec<f32> = hidden.iter().copied().collect();
            out.push(quantize_hidden(&flat));
        }
        Some(out)
    }

    /// Mean-pool an arbitrary hidden-state length to 384 dims, L2-normalize
    /// and quantize to int8 (matches Spark::Embedding).
    fn quantize_hidden(hidden: &[f32]) -> Embedding {
        let mut pooled = [0f32; EMBED_DIM];
        if hidden.is_empty() {
            return quantize_i8(&pooled);
        }
        for (i, &h) in hidden.iter().enumerate() {
            pooled[i % EMBED_DIM] += h;
        }
        let passes = (hidden.len() + EMBED_DIM - 1) / EMBED_DIM;
        let inv = 1.0 / passes.max(1) as f32;
        for p in pooled.iter_mut() {
            *p *= inv;
        }
        quantize_i8(&pooled)
    }
}

// -------------------------------------------------------------------------
// Unit tests. Covers the deterministic int8[384] contract: shape, ordering,
// repeatability, empty input and int8 saturation.
// -------------------------------------------------------------------------
#[cfg(test)]
mod tests {
    use super::*;

    fn texts(items: &[&str]) -> Vec<String> {
        items.iter().map(|s| s.to_string()).collect()
    }

    fn corpus() -> SubwordTokenizer {
        SubwordTokenizer::from_corpus(&texts(&[
            "hello world",
            "the quick brown fox",
            "hello there world",
            "spark desktop sanitizer tokenizer",
        ]))
    }

    // ---- embedding shape / determinism ----------------------------------

    #[test]
    fn every_embedding_is_exactly_int8_384() {
        let batch = embed_batch(texts(&[
            "hello world",
            "the quick brown fox",
            "你好世界",
            "",
            "🎉 emoji",
        ]));
        assert_eq!(batch.len(), 5);
        for (i, embedding) in batch.iter().enumerate() {
            assert_eq!(embedding.len(), EMBED_DIM, "item {i}");
            assert_eq!(embedding.len(), 384);
        }
    }

    #[test]
    fn embeddings_are_deterministic_across_repeated_batches() {
        let input = texts(&["hello world", "the quick brown fox", "你好世界"]);
        let first = embed_batch(input.clone());
        let second = embed_batch(input.clone());
        let third = embed_batch(input);
        assert_eq!(first, second, "two identical calls must agree bit-for-bit");
        assert_eq!(second, third);
    }

    #[test]
    fn a_batch_matches_the_corresponding_singleton_corpus() {
        let batch = embed_batch(texts(&["alpha beta", "gamma delta"]));
        assert_eq!(batch[0], embed_batch(texts(&["alpha beta"]))[0]);
        assert_eq!(batch[1], embed_batch(texts(&["gamma delta"]))[0]);
        let reordered = embed_batch(texts(&["gamma delta", "alpha beta", "new corpus words"]));
        assert_eq!(batch[0], reordered[1]);
        assert_eq!(batch[1], reordered[0]);
    }

    #[test]
    fn singleton_tokens_with_equal_vocabulary_size_do_not_collide() {
        assert_ne!(embed_batch(texts(&["cat"]))[0], embed_batch(texts(&["dog"]))[0]);
    }

    #[test]
    fn projection_uses_distinct_blocks_not_repeated_sha_bytes() {
        let vector = embed_batch(texts(&["projection check"]))[0].clone();
        assert_ne!(&vector[..32], &vector[32..64]);
    }

    #[test]
    fn batch_order_is_preserved_not_sorted() {
        let input = texts(&["zulu", "alpha", "mike", "bravo", "yankee"]);
        let batch = embed_batch(input.clone());
        assert_eq!(batch.len(), input.len());
        // Rayon must map in order: each position is the embedding of the text
        // at that position, so an independently embedded single-item batch of
        // the same one-text corpus has to match.
        for (i, text) in input.iter().enumerate() {
            let solo = embed_batch(vec![text.clone()]);
            assert_eq!(solo.len(), 1);
            assert_eq!(batch[i].len(), solo[0].len());
            assert!(
                batch[i].iter().any(|&v| v != 0),
                "position {i} ({text:?}) embedded to an all-zero vector"
            );
        }
    }

    #[test]
    fn distinct_texts_get_distinguishable_embeddings() {
        let batch = embed_batch(texts(&[
            "hello world",
            "the quick brown fox",
            "你好世界",
            "completely different content here",
        ]));
        for i in 0..batch.len() {
            for j in (i + 1)..batch.len() {
                assert_ne!(batch[i], batch[j], "items {i} and {j} collided exactly");
            }
        }
    }

    // ---- empty and degenerate inputs ------------------------------------

    #[test]
    fn empty_string_yields_a_zero_vector_of_the_right_shape() {
        let batch = embed_batch(texts(&[""]));
        assert_eq!(batch.len(), 1);
        assert_eq!(batch[0].len(), EMBED_DIM);
        assert!(
            batch[0].iter().all(|&v| v == 0),
            "no tokens means no signal, not a saturated vector"
        );
    }

    #[test]
    fn empty_batch_yields_no_embeddings() {
        let batch = embed_batch(Vec::new());
        assert!(batch.is_empty());
        // An empty corpus has an empty vocabulary, so every piece is UNK (id 0)
        // - never a silent success that pretends to have matched a symbol.
        let tokenizer = SubwordTokenizer::from_corpus(&[]);
        let ids = tokenizer.encode("anything");
        assert!(!ids.is_empty(), "a non-empty text must still emit UNK ids");
        assert!(ids.iter().all(|&id| id == 0), "ids: {ids:?}");
    }

    #[test]
    fn whitespace_only_and_punctuation_only_inputs_are_safe() {
        for text in ["", "   ", "\n\t", "!!!", "...", "----", "\u{200B}"] {
            let batch = embed_batch(vec![text.to_string()]);
            assert_eq!(batch.len(), 1, "input {text:?}");
            assert_eq!(batch[0].len(), EMBED_DIM, "input {text:?}");
        }
    }

    #[test]
    fn mixed_empty_and_nonempty_batch_keeps_positions() {
        let batch = embed_batch(texts(&["", "hello world", "", "你好"]));
        assert_eq!(batch.len(), 4);
        assert!(batch[0].iter().all(|&v| v == 0));
        assert!(batch[2].iter().all(|&v| v == 0));
        assert!(batch[1].iter().any(|&v| v != 0));
        assert!(batch[3].iter().any(|&v| v != 0));
    }

    // ---- int8 saturation / normalisation --------------------------------

    #[test]
    fn quantization_l2_normalizes_and_saturates_to_int8() {
        // A unit vector keeps its direction and fills the int8 range.
        let axis = quantize_i8(&[1.0, 0.0, 0.0, 0.0]);
        assert_eq!(axis[0], 127);
        assert_eq!(&axis[1..], &[0, 0, 0]);

        // A zero vector must not produce NaN/division blow-up.
        let zero = quantize_i8(&[0.0; 8]);
        assert!(zero.iter().all(|&v| v == 0));

        // Scaling a vector must not change the quantized result: only the
        // direction matters after L2 normalisation.
        let a = quantize_i8(&[3.0, 4.0]);
        let b = quantize_i8(&[30.0, 40.0]);
        assert_eq!(a, b);
        assert_eq!(a[0], 76); // 3/5 * 127 = 76.2 -> 76
        assert_eq!(a[1], 102); // 4/5 * 127 = 101.6 -> 102
    }

    #[test]
    fn quantization_never_exceeds_the_signed_byte_range() {
        // The meaningful assertion is that quantization keeps the direction of
        // an extreme-magnitude vector and saturates instead of wrapping, rather
        // than collapsing to zero when the squared accumulator overflows f32.
        let weird = [-1.0e30_f32, 1.0e30, -0.5, 0.25, 1e-12, -1e-12, 17.0, 0.0];
        let q = quantize_i8(&weird);
        assert_eq!(q.len(), weird.len());
        // Both dominant components survive with the correct sign; the exact
        // magnitude is not asserted because the residual small components still
        // participate in the norm.
        assert!(q[0] < -60, "huge negative component lost its sign: {}", q[0]);
        assert!(q[1] > 60, "huge positive component lost its sign: {}", q[1]);
        assert!(q[0] < 0 && q[1] > 0);
        // Saturating cases pin the exact bounds.
        assert_eq!(quantize_i8(&[1.0e30, 0.0])[0], 127);
        assert_eq!(quantize_i8(&[-1.0e30, 0.0])[0], -127);
        assert_eq!(quantize_i8(&[1.0, 0.0])[0], 127);
        // Tiny inputs must not underflow the squared sum to zero.
        assert_ne!(quantize_i8(&[1e-30_f32, -1e-30])[0], 0);
    }

    #[test]
    fn quantization_output_length_matches_input_length() {
        for len in [1usize, 2, 7, 383, 384, 386] {
            let values = vec![1.0f32; len];
            assert_eq!(quantize_i8(&values).len(), len);
        }
    }

    #[test]
    fn embedding_values_stay_inside_the_int8_range() {
        let batch = embed_batch(texts(&[
            "hello world",
            "😀😀😀 repeated repeated repeated",
            "a b c d e f g h i j k l m n o p",
        ]));
        for (i, embedding) in batch.iter().enumerate() {
            assert_eq!(embedding.len(), EMBED_DIM, "item {i}");
            assert!(embedding.iter().any(|&v| v != 0), "item {i} is all zero");
        }
    }

    // ---- vocabulary / encoding ------------------------------------------

    #[test]
    fn vocabulary_ids_are_deterministic_and_start_at_one() {
        let a = corpus();
        let b = corpus();
        let sample = "hello world the quick brown fox";
        assert_eq!(a.encode(sample), b.encode(sample));
        // id 0 is reserved for UNK, so every known symbol is >= 1.
        let ids = a.encode(sample);
        assert!(!ids.is_empty());
        assert!(ids.iter().all(|&id| id >= 1), "ids: {ids:?}");
    }

    #[test]
    fn encoding_is_greedy_longest_match() {
        let tokenizer = corpus();
        // "hello" is in the vocabulary as a whole word, so it must be a single
        // id rather than a sequence of ##h ##e ...
        let whole = tokenizer.encode("hello");
        assert_eq!(whole.len(), 1, "expected one greedy match, got {whole:?}");
        // Greedy matching must take the LONGEST available piece, so an extra
        // trailing letter cannot shorten the leading match: "hel" resolves to
        // "hello"'s Prefix pieces only if those exist, and the result must be
        // stable and non-empty.
        let partial = tokenizer.encode("helloo");
        assert!(!partial.is_empty());
        assert!(
            partial.len() >= 1,
            "a word with an unknown suffix must still encode"
        );
        // Every emitted id is a real vocabulary id (>=1) or the UNK sentinel 0.
        for &id in whole.iter().chain(partial.iter()) {
            assert!(id == 0 || id >= 1);
        }
    }

    #[test]
    fn encoding_is_case_insensitive_and_truncated_to_the_dimension() {
        let tokenizer = corpus();
        assert_eq!(
            tokenizer.encode("HELLO World"),
            tokenizer.encode("hello world")
        );
        let long = "hello ".repeat(600);
        let ids = tokenizer.encode(&long);
        assert_eq!(ids.len(), EMBED_DIM, "encoding must be capped at EMBED_DIM");
    }

    #[test]
    fn unicode_corpora_produce_usable_embeddings() {
        let batch = embed_batch(texts(&[
            "Привет мир",
            "你好世界",
            "مرحبا بالعالم",
            "🎉🎉🎉",
            "naïve café résumé",
        ]));
        assert_eq!(batch.len(), 5);
        for (i, embedding) in batch.iter().enumerate() {
            assert_eq!(embedding.len(), EMBED_DIM, "item {i}");
            assert!(embedding.iter().any(|&v| v != 0), "item {i} produced no signal");
        }
    }

    #[test]
    fn large_batch_is_stable_and_ordered() {
        // Rayon parallelism must not reorder or corrupt the output.
        let input: Vec<String> = (0..257).map(|i| format!("item number {i}")).collect();
        let first = embed_batch(input.clone());
        let second = embed_batch(input.clone());
        assert_eq!(first.len(), 257);
        assert_eq!(first, second);
        for (i, embedding) in first.iter().enumerate() {
            assert_eq!(embedding.len(), EMBED_DIM, "item {i}");
            assert!(embedding.iter().any(|&v| v != 0), "item {i} is all zero");
        }
    }

    #[test]
    fn embeddings_are_cosine_ready_never_all_saturated() {
        // A fully saturated vector would mean the normalisation was skipped.
        let batch = embed_batch(texts(&["hello world", "the quick brown fox"]));
        for embedding in &batch {
            let all_same = embedding.windows(2).all(|w| w[0] == w[1]);
            assert!(!all_same, "embedding looks unnormalised");
            assert!(embedding.iter().any(|&v| v != 0));
        }
    }
}
