#!/usr/bin/env python3
"""Verify Spark Desktop static Cyrillic font catalog and Hugging Face AI model
catalog URLs, byte sizes, and SHA-256 digests without downloading multi-GB weights."""
from __future__ import annotations

import argparse
import hashlib
import json
import sys
import urllib.request

USER_AGENT = "SparkDesktopCatalogVerifier/1.0"

HF_TARGETS = [
    # Compact LLMs
    ("gemma3-1b", "bartowski/google_gemma-3-1b-it-GGUF", "google_gemma-3-1b-it-Q4_K_M.gguf"),
    ("qwen25-1.5b", "Qwen/Qwen2.5-1.5B-Instruct-GGUF", "qwen2.5-1.5b-instruct-q4_k_m.gguf"),
    ("qwen3-1.7b", "unsloth/Qwen3-1.7B-GGUF", "Qwen3-1.7B-Q4_K_M.gguf"),
    ("llama32-1b", "bartowski/Llama-3.2-1B-Instruct-GGUF", "Llama-3.2-1B-Instruct-Q4_K_M.gguf"),
    # Balanced LLMs
    ("qwen25-3b", "Qwen/Qwen2.5-3B-Instruct-GGUF", "qwen2.5-3b-instruct-q4_k_m.gguf"),
    ("llama32-3b", "bartowski/Llama-3.2-3B-Instruct-GGUF", "Llama-3.2-3B-Instruct-Q4_K_M.gguf"),
    ("qwen3-4b", "Qwen/Qwen3-4B-GGUF", "Qwen3-4B-Q4_K_M.gguf"),
    ("phi4-mini", "bartowski/microsoft_Phi-4-mini-instruct-GGUF", "microsoft_Phi-4-mini-instruct-Q4_K_M.gguf"),
    # High-Quality LLMs
    ("qwen25-7b", "bartowski/Qwen2.5-7B-Instruct-GGUF", "Qwen2.5-7B-Instruct-Q4_K_M.gguf"),
    ("deepseek-r1-7b", "bartowski/DeepSeek-R1-Distill-Qwen-7B-GGUF", "DeepSeek-R1-Distill-Qwen-7B-Q4_K_M.gguf"),
    # Whisper STT
    ("whisper-tiny", "ggerganov/whisper.cpp", "ggml-tiny.bin"),
    ("whisper-small", "ggerganov/whisper.cpp", "ggml-small.bin"),
    ("whisper-medium-q5", "ggerganov/whisper.cpp", "ggml-medium-q5_0.bin"),
    ("whisper-large-v3-turbo", "ggerganov/whisper.cpp", "ggml-large-v3-turbo-q5_0.bin"),
    # 384-dim INT8 ONNX Embeddings (multi-file bundles: model_int8.onnx + tokenizer.json)
    ("e5-small-int8-onnx", "Xenova/multilingual-e5-small", "onnx/model_int8.onnx"),
    ("e5-small-int8-tok", "Xenova/multilingual-e5-small", "tokenizer.json"),
    ("minilm-l12-int8-onnx", "Xenova/paraphrase-multilingual-MiniLM-L12-v2", "onnx/model_int8.onnx"),
    ("minilm-l12-int8-tok", "Xenova/paraphrase-multilingual-MiniLM-L12-v2", "tokenizer.json"),
]

# Pinned commits for static TTF font repos (avoids GitHub API rate limits and guarantees
# bit-for-bit reproducible raw URLs + SHA-256 hashes).
PINNED_GH_REVS = {
    "google/fonts": "5026800714d07231937d92eb4cceabf06e05d74e",
    "IBM/plex": "ba3013d72a8419a22c758cc51c44e04ac7ea565b",
    "JetBrains/JetBrainsMono": "19371302b95d218af43299bce79ddbddd0bc364d",
    "adobe-fonts/source-sans": "87b37a2daaed80fcb8e8ccb0085c4d72ddade12e",
    "adobe-fonts/source-code-pro": "803b7e23ec97ae58b6232ea76519a76d428ba268",
    "googlefonts/roboto": "38062f4b4a0be4346d07a928408da21602545e9e",
}

# Official upstream repositories hosting true static TTF weight files (Windows GDI-safe, Cyrillic-verified).
STATIC_FONT_TARGETS = [
    # UI Fonts (6 Cyrillic-verified static TTF families)
    ("sourcesans3", "UI", "Source Sans 3", "OFL-1.1", "adobe-fonts/source-sans", "TTF", ["SourceSans3-Regular.ttf", "SourceSans3-Medium.ttf", "SourceSans3-Semibold.ttf", "SourceSans3-Bold.ttf"]),
    ("roboto", "UI", "Roboto", "Apache-2.0", "googlefonts/roboto", "src/hinted", ["Roboto-Regular.ttf", "Roboto-Medium.ttf", "Roboto-Bold.ttf"]),
    ("firasans", "UI", "Fira Sans", "OFL-1.1", "google/fonts", "ofl/firasans", ["FiraSans-Regular.ttf", "FiraSans-Medium.ttf", "FiraSans-SemiBold.ttf", "FiraSans-Bold.ttf"]),
    ("ibmplexsans", "UI", "IBM Plex Sans", "OFL-1.1", "IBM/plex", "packages/plex-sans/fonts/complete/ttf", ["IBMPlexSans-Regular.ttf", "IBMPlexSans-Medium.ttf", "IBMPlexSans-SemiBold.ttf", "IBMPlexSans-Bold.ttf"]),
    ("ptsans", "UI", "PT Sans", "OFL-1.1", "google/fonts", "ofl/ptsans", ["PT_Sans-Web-Regular.ttf", "PT_Sans-Web-Bold.ttf"]),
    ("ubuntu", "UI", "Ubuntu", "UFL-1.0", "google/fonts", "ufl/ubuntu", ["Ubuntu-Regular.ttf", "Ubuntu-Medium.ttf", "Ubuntu-Bold.ttf"]),
    # Monospace Fonts (5 Cyrillic-verified static TTF families)
    ("jetbrainsmono", "Mono", "JetBrains Mono", "OFL-1.1", "JetBrains/JetBrainsMono", "fonts/ttf", ["JetBrainsMono-Regular.ttf", "JetBrainsMono-Medium.ttf", "JetBrainsMono-Bold.ttf"]),
    ("firamono", "Mono", "Fira Mono", "OFL-1.1", "google/fonts", "ofl/firamono", ["FiraMono-Regular.ttf", "FiraMono-Medium.ttf", "FiraMono-Bold.ttf"]),
    ("ibmplexmono", "Mono", "IBM Plex Mono", "OFL-1.1", "google/fonts", "ofl/ibmplexmono", ["IBMPlexMono-Regular.ttf", "IBMPlexMono-Medium.ttf", "IBMPlexMono-Bold.ttf"]),
    ("sourcecodepro", "Mono", "Source Code Pro", "OFL-1.1", "adobe-fonts/source-code-pro", "TTF", ["SourceCodePro-Regular.ttf", "SourceCodePro-Medium.ttf", "SourceCodePro-Bold.ttf"]),
    ("cousine", "Mono", "Cousine", "Apache-2.0", "google/fonts", "ofl/cousine", ["Cousine-Regular.ttf", "Cousine-Bold.ttf"]),
]


def http_get(url: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=25) as resp:
        return resp.read()


def http_json(url: str):
    return json.loads(http_get(url).decode("utf-8"))


def probe_hf() -> list[dict]:
    repo_rev: dict[str, str] = {}
    tree_cache: dict[tuple[str, str], list] = {}
    results = []
    for item_id, repo, path in HF_TARGETS:
        try:
            if repo not in repo_rev:
                info = http_json(f"https://huggingface.co/api/models/{repo}")
                repo_rev[repo] = info["sha"]
            rev = repo_rev[repo]
            subdir = path.rsplit("/", 1)[0] if "/" in path else ""
            key = (repo, subdir)
            if key not in tree_cache:
                tree_url = f"https://huggingface.co/api/models/{repo}/tree/{rev}"
                if subdir:
                    tree_url += f"/{subdir}"
                tree_cache[key] = http_json(tree_url)
            hit = next((x for x in tree_cache[key] if x.get("path") == path), None)
            if not hit:
                cands = [x.get("path") for x in tree_cache[key] if "q4_k_m" in x.get("path", "").lower()]
                results.append({"id": item_id, "ok": False, "repo": repo, "path": path, "candidates": cands[:5]})
                continue
            lfs = hit.get("lfs") or {}
            size = lfs.get("size") or hit.get("size") or 0
            sha256 = lfs.get("oid") or ""
            url = f"https://huggingface.co/{repo}/resolve/{rev}/{path}"
            if not sha256 and size < 25 * 1024 * 1024:
                sha256 = hashlib.sha256(http_get(url)).hexdigest()
            results.append({
                "id": item_id,
                "ok": True,
                "repo": repo,
                "rev": rev,
                "path": path,
                "url": url,
                "bytes": size,
                "sha256": sha256,
            })
        except Exception as exc:
            results.append({"id": item_id, "ok": False, "repo": repo, "path": path, "error": str(exc)})
    return results


def probe_fonts() -> list[dict]:
    commits: dict[str, str] = dict(PINNED_GH_REVS)
    families = []
    for fid, kind, name, lic, repo, subdir, files in STATIC_FONT_TARGETS:
        try:
            if repo not in commits:
                info = http_json(f"https://api.github.com/repos/{repo}")
                branch = info["default_branch"]
                commits[repo] = http_json(f"https://api.github.com/repos/{repo}/commits/{branch}")["sha"]
            rev = commits[repo]
            fam_files = []
            for fname in files:
                url = f"https://raw.githubusercontent.com/{repo}/{rev}/{subdir}/{fname}"
                try:
                    data = http_get(url)
                    magic_ok = data[:4] in (b"\x00\x01\x00\x00", b"OTTO", b"ttcf", b"true")
                    fam_files.append({
                        "file": fname,
                        "ok": magic_ok,
                        "url": url,
                        "bytes": len(data),
                        "sha256": hashlib.sha256(data).hexdigest(),
                    })
                except Exception as exc:
                    fam_files.append({"file": fname, "ok": False, "url": url, "error": str(exc)})
            families.append({"id": fid, "kind": kind, "name": name, "license": lic, "repo": repo, "rev": rev, "files": fam_files})
        except Exception as exc:
            families.append({"id": fid, "kind": kind, "name": name, "license": lic, "repo": repo, "error": str(exc), "files": []})
    return families


def main(argv=None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--probe", action="store_true")
    parser.add_argument("--out", default="")
    args = parser.parse_args(argv)
    hf = probe_hf()
    fonts = probe_fonts()
    payload = {"hf": hf, "fonts": fonts}
    text = json.dumps(payload, indent=2)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        print(text)
    hf_fail = [x for x in hf if not x.get("ok")]
    total_ff = sum(len(fam["files"]) for fam in fonts)
    font_fail = [f for fam in fonts for f in fam["files"] if not f.get("ok")]
    fam_err = [fam for fam in fonts if fam.get("error")]
    print(f"SUMMARY: hf_ok={len(hf)-len(hf_fail)}/{len(hf)} font_files_ok={total_ff-len(font_fail)}/{total_ff} fam_err={len(fam_err)}", file=sys.stderr)
    return 0 if (not hf_fail and not font_fail and not fam_err) else 1


if __name__ == "__main__":
    raise SystemExit(main())
