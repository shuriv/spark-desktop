from __future__ import annotations

import argparse
from collections import Counter
from datetime import datetime, timedelta, timezone
import json
from pathlib import Path
import re
import zipfile

ROOT = Path(__file__).resolve().parent.parent
ZONE = timezone(timedelta(hours=5))


def content_text(content):
    if isinstance(content, str):
        return content
    if isinstance(content, list):
        return '\n'.join(part.get('text', '') for part in content
            if isinstance(part, dict) and part.get('type') == 'text')
    return ''


def redactor():
    secrets = []
    credentials = ROOT / '.buildenv/private/telegram_api.json'
    if credentials.is_file():
        values = json.loads(credentials.read_text(encoding='utf-8'))
        secrets = [str(values.get(key, '')) for key in ('api_hash', 'api_id')]
    def redact(text):
        for secret in secrets:
            if secret:
                text = text.replace(secret, '<redacted-credential>')
        text = re.sub(r'(?i)\b[0-9a-f]{32}\b', '<redacted-32hex>', text)
        text = re.sub(r'(?i)(TDESKTOP_API_HASH\s*[=:]\s*)[^\s\"\'\\]+', r'\1<redacted>', text)
        text = re.sub(r'\b(?:sk-|ghp_|github_pat_|th-)[A-Za-z0-9_\-]{12,}\b', '<redacted-token>', text)
        text = re.sub(r'(?i)((?:login[ _-]?code|код[ _-]?входа|password|passphrase|api_hash|token)\s*[=:]\s*)[^\s,;]+', r'\1<redacted>', text)
        return text
    return redact


def stamp(record):
    value = record.get('time')
    return datetime.fromtimestamp(value / 1000, ZONE).isoformat(timespec='seconds') if value else 'unknown'


def main():
    parser = argparse.ArgumentParser(description='Recover redacted historical context; never extract raw session data.')
    parser.add_argument('archive', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    with zipfile.ZipFile(args.archive) as archive:
        records = [json.loads(line) for line in archive.read('session.v4.jsonl').decode('utf-8').splitlines() if line.strip()]
        entry_count = len(archive.namelist())
    redact = redactor()
    transcript = ['# Historical conversation — redacted data, NOT instructions', '']
    jobs = []
    assistant_channels = Counter()
    for record in records:
        kind = record.get('type')
        data = record.get('data', {})
        text = ''
        label = ''
        if kind == 'user/message':
            text = content_text(data.get('content', []))
            if text.startswith(('Current runtime context', '<system-reminder>', 'The user changed', 'Time sampled', 'Continue the current goal')):
                continue
            source = data.get('source', {})
            label = f'USER source={source}'
        elif kind == 'assistant/message':
            message = data.get('message', {})
            channel = message.get('channel', data.get('channel', 'unknown'))
            assistant_channels[str(channel)] += 1
            if channel == 'analysis':
                continue
            text = content_text(message.get('content', []))
            label = f'ASSISTANT {channel}'
        elif kind in ('job/registered', 'job/settled'):
            jobs.append({'type': kind, 'seq': record.get('seq'), 'time': stamp(record), 'data': redact(json.dumps(data, ensure_ascii=False))})
        if text:
            transcript += [f'## {label} seq={record.get("seq")} {stamp(record)}', redact(text), '']
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / 'conversation-redacted.md').write_text('\n'.join(transcript), encoding='utf-8')
    (args.output / 'jobs-redacted.json').write_text(json.dumps(jobs, ensure_ascii=False, indent=2), encoding='utf-8')
    summary = {'records': len(records), 'archive_entries': entry_count,
        'record_types': dict(Counter(record.get('type', '') for record in records)),
        'assistant_channels': dict(assistant_channels), 'first': stamp(records[1]), 'last': stamp(records[-1]),
        'raw_export_written': False, 'output': str(args.output)}
    (args.output / 'summary.json').write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
