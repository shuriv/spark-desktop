#!/usr/bin/env python3
"""Unit tests for Spark 3.1 crash-safe wallpaper invariants, static Cyrillic font catalog,
expanded AI model catalog manifests, and zero-cringe UI guarantees."""
from __future__ import annotations

import pathlib
import re
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC_ROOT = REPO_ROOT / ".buildenv" / "tdesktop" / "Telegram" / "SourceFiles"


class TestSpark31WallpaperAndCatalogs(unittest.TestCase):
    def test_no_qmovie_in_wallpaper_engine(self) -> None:
        wp_cpp = (SRC_ROOT / "spark" / "theme" / "spark_wallpaper_engine.cpp").read_text(encoding="utf-8")
        self.assertNotIn("QMovie", wp_cpp, "QMovie must be completely removed from wallpaper engine")
        self.assertNotIn("frameCache", wp_cpp, "192 MiB frameCache must be removed")
        self.assertIn("WallpaperLoadPending", wp_cpp)
        self.assertIn("WallpaperQuarantine", wp_cpp)
        self.assertIn("kStaticAllocLimitMb = 128", wp_cpp)
        self.assertIn("setAllocationLimit(", wp_cpp)
        self.assertIn("AV_PIX_FMT_PAL8", wp_cpp)

    def test_quick_hud_has_zero_emojis_and_no_streamer_blur(self) -> None:
        hud_cpp = (SRC_ROOT / "spark" / "ui" / "spark_quick_hud_bar.cpp").read_text(encoding="utf-8")
        self.assertNotIn("\\xF0\\x9F", hud_cpp, "Color Unicode emojis forbidden in QuickHudBar")
        self.assertNotIn("selectiveStreamerBlur", hud_cpp, "Streamer blur button must be removed from QuickHudBar")
        self.assertIn("menuIconStealth", hud_cpp)
        self.assertIn("menuIconNotifications", hud_cpp)
        self.assertIn("menuIconHourglass", hud_cpp)
        self.assertIn("menuIconChats", hud_cpp)
        self.assertIn("menuIconSoundOn", hud_cpp)

    def test_no_cyber_neon_preset_or_icon_in_ui(self) -> None:
        theme_ui = (SRC_ROOT / "spark" / "ui" / "spark_theme_studio_ui.cpp").read_text(encoding="utf-8")
        settings_ui = (SRC_ROOT / "spark" / "ui" / "spark_settings_box.cpp").read_text(encoding="utf-8")
        self.assertNotIn("Cyber Neon", theme_ui)
        self.assertIn("Discord Frost", theme_ui)
        self.assertIn("Graphite Slate", theme_ui)
        # Settings icon picker vector must exclude CyberNeon and GoldPrestige
        picker_section = settings_ui.split("const auto presets = std::vector<AppIconPreset>{", 1)[1].split("};", 1)[0]
        self.assertNotIn("CyberNeon", picker_section)
        self.assertNotIn("GoldPrestige", picker_section)
        self.assertIn("Obsidian", picker_section)
        self.assertIn("StealthGray", picker_section)

    def test_font_catalog_pinned_static_ttfs_only(self) -> None:
        font_cpp = (SRC_ROOT / "spark" / "fonts" / "spark_font_catalog.cpp").read_text(encoding="utf-8")
        urls = re.findall(r'https://[^\s"]+\.ttf', font_cpp)
        self.assertGreaterEqual(len(urls), 28, "Expected >= 28 pinned static TTF files across catalog")
        for url in urls:
            self.assertNotIn("[wght]", url, f"Variable font forbidden on Windows GDI: {url}")
            self.assertNotIn("/main/", url, f"Unpinned main branch URL forbidden: {url}")
        hashes = re.findall(r'QStringLiteral\("([0-9a-f]{64})"\)', font_cpp)
        self.assertEqual(len(hashes), len(urls), "Every catalog font file must carry a 64-hex SHA-256")

    def test_ai_model_catalog_pinned_hf_urls_and_384_dim_embeddings(self) -> None:
        model_cpp = (SRC_ROOT / "spark" / "ai" / "spark_model_catalog.cpp").read_text(encoding="utf-8")
        urls = re.findall(r'https://huggingface\.co/[^\s"]+', model_cpp)
        self.assertEqual(len(urls), 18, "Expected 18 pinned Hugging Face download file specs")
        for url in urls:
            self.assertNotIn("/resolve/main/", url, f"Unpinned /resolve/main/ URL forbidden: {url}")
            self.assertRegex(url, r"/resolve/[0-9a-f]{40}/", f"URL must pin 40-char commit hash: {url}")
        hashes = re.findall(r'QStringLiteral\("([0-9a-f]{64})"\)', model_cpp)
        self.assertEqual(len(hashes), 18, "Every catalog model file must carry a 64-hex SHA-256")
        self.assertIn("multilingual-e5-small", model_cpp)
        self.assertIn("tokenizer.json", model_cpp)
        self.assertIn("384", model_cpp)

    def test_llama_engine_chat_template_and_stop_tokens(self) -> None:
        llama_cpp = (SRC_ROOT / "spark" / "ai" / "spark_llama_engine.cpp").read_text(encoding="utf-8")
        self.assertIn("llama_model_chat_template", llama_cpp)
        self.assertIn("llama_chat_apply_template", llama_cpp)
        self.assertIn("<end_of_turn>", llama_cpp)
        self.assertIn("<|end|>", llama_cpp)
        self.assertIn("<|eot_id|>", llama_cpp)

    def test_asset_installer_security_guards(self) -> None:
        inst_cpp = (SRC_ROOT / "spark" / "core" / "spark_asset_installer.cpp").read_text(encoding="utf-8")
        self.assertIn("https", inst_cpp)
        self.assertIn("isLoopback", inst_cpp)
        self.assertIn("QStorageInfo", inst_cpp)
        self.assertIn("QCryptographicHash::Sha256", inst_cpp)
        self.assertIn("Range", inst_cpp)

    def test_pch_and_palette_files_untouched(self) -> None:
        # Guard against accidental edits to high-rebuild upstream files
        import subprocess
        diff = subprocess.check_output(
            ["git", "-C", str(REPO_ROOT / ".buildenv" / "tdesktop"), "diff", "--name-only"],
            text=True,
        )
        for forbidden in ("colors.palette", "basic.style", "stdafx.h", "style_core_font.h"):
            self.assertNotIn(forbidden, diff, f"Must not modify {forbidden}")


if __name__ == "__main__":
    unittest.main()
