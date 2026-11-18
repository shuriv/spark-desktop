"""Spark Desktop - stdlib urllib-backed ``requests`` compatible HTTP client."""

from __future__ import annotations

import base64 as _base64
import http.cookiejar as _cookiejar
import json as _json
import mimetypes as _mimetypes
import os as _os
import socket as _socket
import ssl as _ssl
import urllib.error as _urllib_error
import urllib.parse as _urllib_parse
import urllib.request as _urllib_request
import uuid as _uuid


class RequestException(IOError):
    """Base exception for HTTP request errors."""

    def __init__(self, *args, response=None, request=None):
        super().__init__(*args)
        self.response = response
        self.request = request


class HTTPError(RequestException):
    """An HTTP error occurred."""


class Timeout(RequestException):
    """The request timed out."""


class ConnectionError(RequestException):
    """A connection error occurred."""


class _CaseInsensitiveDict(dict):
    def __init__(self, items=None):
        super().__init__()
        self._lower = {}
        if items:
            if isinstance(items, dict):
                iterator = items.items()
            else:
                iterator = items
            for k, v in iterator:
                self[k] = v

    def __setitem__(self, key, value):
        sk = str(key)
        lk = sk.lower()
        old = self._lower.get(lk)
        if old is not None and old != sk:
            super().pop(old, None)
        self._lower[lk] = sk
        super().__setitem__(sk, value)

    def __getitem__(self, key):
        sk = self._lower.get(str(key).lower(), str(key))
        return super().__getitem__(sk)

    def get(self, key, default=None):
        sk = self._lower.get(str(key).lower())
        if sk is None:
            return default
        return super().get(sk, default)

    def __contains__(self, key):
        return str(key).lower() in self._lower


class Response:
    """Minimal ``requests.Response`` compatible response object."""

    def __init__(self, status_code=200, content=b"", headers=None, url="",
                 reason=""):
        self.status_code = int(status_code)
        self.content = content if isinstance(content, (bytes, bytearray)) else bytes(content)
        self.headers = _CaseInsensitiveDict(headers or {})
        self.url = str(url or "")
        self.reason = str(reason or "")
        self.encoding = self._detect_encoding()

    def _detect_encoding(self):
        ct = self.headers.get("Content-Type", "")
        if "charset=" in ct.lower():
            for part in ct.split(";"):
                part = part.strip()
                if part.lower().startswith("charset="):
                    return part.split("=", 1)[1].strip().strip("\"'")
        return "utf-8"

    @property
    def ok(self) -> bool:
        return 200 <= self.status_code < 400

    @property
    def text(self) -> str:
        enc = self.encoding or "utf-8"
        try:
            return self.content.decode(enc, errors="replace")
        except LookupError:
            return self.content.decode("utf-8", errors="replace")

    def json(self, **kwargs):
        return _json.loads(self.text, **kwargs)

    def raise_for_status(self):
        if 400 <= self.status_code < 600:
            kind = "Client" if self.status_code < 500 else "Server"
            raise HTTPError(
                f"{self.status_code} {kind} Error: {self.reason} for url: {self.url}",
                response=self,
            )

    def iter_content(self, chunk_size=8192):
        size = max(1, int(chunk_size or 8192))
        for offset in range(0, len(self.content), size):
            yield self.content[offset : offset + size]

    def close(self):
        pass

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def __repr__(self):
        return f"<Response [{self.status_code}]>"


class _NoRedirectHandler(_urllib_request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def _encode_multipart(data, files):
    boundary = "----SparkBoundary" + _uuid.uuid4().hex
    lines = []

    if isinstance(data, dict):
        items = list(data.items())
    elif isinstance(data, (list, tuple)):
        items = list(data)
    else:
        items = []

    for key, value in items:
        lines.append(f"--{boundary}\r\n".encode("ascii"))
        lines.append(
            f'Content-Disposition: form-data; name="{key}"\r\n\r\n'.encode("utf-8")
        )
        val_bytes = value if isinstance(value, bytes) else str(value).encode("utf-8")
        lines.append(val_bytes)
        lines.append(b"\r\n")

    file_items = files.items() if isinstance(files, dict) else list(files)
    for field_name, file_spec in file_items:
        filename = "file"
        content_type = None
        if isinstance(file_spec, (tuple, list)):
            if len(file_spec) >= 2:
                filename = str(file_spec[0] or "file")
                file_obj = file_spec[1]
                if len(file_spec) >= 3:
                    content_type = file_spec[2]
            else:
                file_obj = file_spec[0]
        else:
            file_obj = file_spec
            fname = getattr(file_obj, "name", None)
            if fname:
                filename = _os.path.basename(str(fname))
        if hasattr(file_obj, "read"):
            raw = file_obj.read()
        else:
            raw = file_obj
        if isinstance(raw, str):
            raw = raw.encode("utf-8")
        if not content_type:
            content_type = (
                _mimetypes.guess_type(filename)[0] or "application/octet-stream"
            )
        lines.append(f"--{boundary}\r\n".encode("ascii"))
        lines.append(
            f'Content-Disposition: form-data; name="{field_name}"; '
            f'filename="{filename}"\r\n'.encode("utf-8")
        )
        lines.append(f"Content-Type: {content_type}\r\n\r\n".encode("ascii"))
        lines.append(bytes(raw))
        lines.append(b"\r\n")

    lines.append(f"--{boundary}--\r\n".encode("ascii"))
    return b"".join(lines), f"multipart/form-data; boundary={boundary}"


class Session:
    """``requests.Session`` compatible HTTP session."""

    def __init__(self):
        self.headers = _CaseInsensitiveDict({"User-Agent": "SparkDesktop/13.1.5"})
        self.cookies = _cookiejar.CookieJar()
        self.verify = True

    def request(self, method, url, params=None, data=None, json=None,
                headers=None, cookies=None, files=None, auth=None,
                timeout=30, allow_redirects=True, verify=None, stream=False,
                **kwargs):
        method_upper = str(method or "GET").upper()
        target_url = str(url)
        if params:
            parsed = _urllib_parse.urlsplit(target_url)
            existing = _urllib_parse.parse_qsl(parsed.query, keep_blank_values=True)
            extra = (
                list(params.items())
                if isinstance(params, dict)
                else list(params)
            )
            query = _urllib_parse.urlencode(existing + extra, doseq=True)
            target_url = _urllib_parse.urlunsplit(
                (parsed.scheme, parsed.netloc, parsed.path, query, parsed.fragment)
            )

        req_headers = _CaseInsensitiveDict(self.headers)
        if headers:
            for k, v in headers.items():
                req_headers[k] = v

        body = None
        if files is not None:
            body, ct = _encode_multipart(data, files)
            req_headers["Content-Type"] = ct
        elif json is not None:
            body = _json.dumps(json).encode("utf-8")
            if "Content-Type" not in req_headers:
                req_headers["Content-Type"] = "application/json"
        elif data is not None:
            if isinstance(data, (bytes, bytearray)):
                body = bytes(data)
            elif isinstance(data, str):
                body = data.encode("utf-8")
            elif isinstance(data, (dict, list, tuple)):
                body = _urllib_parse.urlencode(data, doseq=True).encode("utf-8")
                if "Content-Type" not in req_headers:
                    req_headers["Content-Type"] = "application/x-www-form-urlencoded"
            else:
                body = str(data).encode("utf-8")

        if auth is not None and isinstance(auth, (tuple, list)) and len(auth) == 2:
            token = _base64.b64encode(f"{auth[0]}:{auth[1]}".encode("utf-8")).decode("ascii")
            req_headers["Authorization"] = f"Basic {token}"

        if cookies and isinstance(cookies, dict):
            cookie_hdr = "; ".join(f"{k}={v}" for k, v in cookies.items())
            if cookie_hdr:
                existing_cookie = req_headers.get("Cookie")
                req_headers["Cookie"] = (
                    f"{existing_cookie}; {cookie_hdr}" if existing_cookie else cookie_hdr
                )

        handlers = [_urllib_request.HTTPCookieProcessor(self.cookies)]
        use_verify = self.verify if verify is None else verify
        if use_verify is False:
            ctx = _ssl.create_default_context()
            ctx.check_hostname = False
            ctx.verify_mode = _ssl.CERT_NONE
            handlers.append(_urllib_request.HTTPSHandler(context=ctx))
        else:
            handlers.append(_urllib_request.HTTPSHandler())
        if not allow_redirects:
            handlers.append(_NoRedirectHandler())
        opener = _urllib_request.build_opener(*handlers)

        req = _urllib_request.Request(
            target_url, data=body, headers=dict(req_headers), method=method_upper
        )
        eff_timeout = 30 if timeout is None else (
            timeout[0] if isinstance(timeout, (tuple, list)) else timeout
        )
        try:
            with opener.open(req, timeout=eff_timeout) as resp:
                raw = resp.read()
                resp_headers = list(resp.headers.items()) if resp.headers else []
                return Response(
                    status_code=getattr(resp, "status", 200),
                    content=raw,
                    headers=resp_headers,
                    url=resp.geturl(),
                    reason=getattr(resp, "reason", "OK"),
                )
        except _urllib_error.HTTPError as exc:
            raw = exc.read() if exc.fp is not None else b""
            resp_headers = list(exc.headers.items()) if exc.headers else []
            return Response(
                status_code=exc.code,
                content=raw,
                headers=resp_headers,
                url=getattr(exc, "url", target_url),
                reason=getattr(exc, "reason", ""),
            )
        except _socket.timeout as exc:
            raise Timeout(str(exc)) from exc
        except _urllib_error.URLError as exc:
            if isinstance(exc.reason, _socket.timeout):
                raise Timeout(str(exc.reason)) from exc
            raise ConnectionError(str(exc.reason)) from exc
        except OSError as exc:
            raise RequestException(str(exc)) from exc

    def get(self, url, **kwargs):
        kwargs.setdefault("allow_redirects", True)
        return self.request("GET", url, **kwargs)

    def post(self, url, data=None, json=None, **kwargs):
        return self.request("POST", url, data=data, json=json, **kwargs)

    def put(self, url, data=None, **kwargs):
        return self.request("PUT", url, data=data, **kwargs)

    def delete(self, url, **kwargs):
        return self.request("DELETE", url, **kwargs)

    def head(self, url, **kwargs):
        kwargs.setdefault("allow_redirects", False)
        return self.request("HEAD", url, **kwargs)

    def patch(self, url, data=None, **kwargs):
        return self.request("PATCH", url, data=data, **kwargs)

    def options(self, url, **kwargs):
        kwargs.setdefault("allow_redirects", True)
        return self.request("OPTIONS", url, **kwargs)

    def close(self):
        pass

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()


def session() -> Session:
    return Session()


def request(method, url, **kwargs) -> Response:
    with Session() as sess:
        return sess.request(method, url, **kwargs)


def get(url, params=None, **kwargs) -> Response:
    return request("GET", url, params=params, **kwargs)


def post(url, data=None, json=None, **kwargs) -> Response:
    return request("POST", url, data=data, json=json, **kwargs)


def put(url, data=None, **kwargs) -> Response:
    return request("PUT", url, data=data, **kwargs)


def delete(url, **kwargs) -> Response:
    return request("DELETE", url, **kwargs)


def head(url, **kwargs) -> Response:
    kwargs.setdefault("allow_redirects", False)
    return request("HEAD", url, **kwargs)


def patch(url, data=None, **kwargs) -> Response:
    return request("PATCH", url, data=data, **kwargs)


def options(url, **kwargs) -> Response:
    return request("OPTIONS", url, **kwargs)


__all__ = [
    "RequestException",
    "HTTPError",
    "Timeout",
    "ConnectionError",
    "Response",
    "Session",
    "session",
    "request",
    "get",
    "post",
    "put",
    "delete",
    "head",
    "patch",
    "options",
]
