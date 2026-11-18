"""Spark Desktop - ``org.telegram.messenger`` controller shim (SDK 1.5.0).

DESKTOP SHIM. Android-oriented (Profile B) exteraGram plugins call
``UserConfig.getInstance(account)``, ``MessagesController.getInstance(account)``,
``SendMessagesHelper.getInstance(account)``, ``ConnectionsManager``,
``AndroidUtilities``, ``LocaleController``, ``ApplicationLoader``,
``NotificationCenter``, and ``Browser``.
"""

from __future__ import annotations

import sys as _sys

DESKTOP_SHIM = True


def _account_key(account):
    try:
        return int(account)
    except (TypeError, ValueError):
        return 0


def _native_mod():
    for name in ("_spark_native_base_plugin", "client_utils"):
        mod = _sys.modules.get(name)
        if mod is not None:
            return mod
    return None


class _ShimMeta(type):
    def __getattr__(cls, name):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)

        class _NestedShim:
            __name__ = f"{cls.__name__}.{name}"

            def __init__(self, *args, **kwargs):
                pass

            def __call__(self, *args, **kwargs):
                return None

            def __getattr__(self, item):
                return lambda *args, **kwargs: None

        return _NestedShim


class UserConfig(metaclass=_ShimMeta):
    """Per-account stand-in for ``org.telegram.messenger.UserConfig``."""

    selectedAccount = 0
    MAX_ACCOUNT_COUNT = 4
    _instances = {}

    def __init__(self, account=0):
        self.account = _account_key(account)
        self._client_user_id = 0
        self._current_user = {
            "id": 0,
            "first_name": "",
            "last_name": "",
            "username": "",
            "phone": "",
            "premium": False,
            "verified": False,
        }

    @classmethod
    def getInstance(cls, account=0):
        key = _account_key(account)
        instance = cls._instances.get(key)
        if instance is None:
            instance = cls(key)
            cls._instances[key] = instance
        return instance

    @classmethod
    def getActivatedAccountsCount(cls):
        return 1

    # ---- read wrappers ----------------------------------------------------
    def getClientUserId(self):
        return int(self._client_user_id)

    def getCurrentUser(self):
        return dict(self._current_user)

    def isClientActivated(self):
        return self._client_user_id != 0

    def isPremium(self):
        return bool(self._current_user.get("premium", False))

    def getActivatedAccount(self):
        return int(self.account)

    def getUserConfig(self):
        return {
            "account": int(self.account),
            "client_user_id": int(self._client_user_id),
            "current_user": dict(self._current_user),
            "desktop_shim": True,
        }

    # ---- action wrappers --------------------------------------------------
    def setClientUserId(self, user_id):
        self._client_user_id = _account_key(user_id)
        self._current_user["id"] = self._client_user_id
        return True

    def updateCurrentUser(self, fields):
        if not isinstance(fields, dict):
            return False
        self._current_user.update(fields)
        return True


class MessagesController(metaclass=_ShimMeta):
    """Per-account stand-in for ``org.telegram.messenger.MessagesController``."""

    _instances = {}

    def __init__(self, account=0):
        self.account = _account_key(account)
        self._dialogs = []
        self._users = {}
        self._chats = {}
        self._unread = {}

    @classmethod
    def getInstance(cls, account=0):
        key = _account_key(account)
        instance = cls._instances.get(key)
        if instance is None:
            instance = cls(key)
            cls._instances[key] = instance
        return instance

    # ---- read wrappers ----------------------------------------------------
    def getMessage(self, message_id):
        return {
            "id": _account_key(message_id),
            "peer_id": 0,
            "message": "",
            "date": 0,
            "out": False,
            "entities": [],
            "desktop_shim": True,
        }

    def getDialogs(self, limit=20):
        try:
            limit = max(0, int(limit))
        except (TypeError, ValueError):
            limit = 0
        return list(self._dialogs[:limit])

    def getUser(self, user_id):
        key = _account_key(user_id)
        return dict(self._users.get(key, {
            "id": key,
            "first_name": "",
            "last_name": "",
            "username": "",
            "desktop_shim": True,
        }))

    def getChat(self, chat_id):
        key = _account_key(chat_id)
        return dict(self._chats.get(key, {
            "id": key,
            "title": "",
            "participants_count": 0,
            "desktop_shim": True,
        }))

    def getUserFull(self, user_id):
        return None

    def getChatFull(self, chat_id):
        return None

    def getDialog(self, peer_id):
        return {
            "peer_id": _account_key(peer_id),
            "unread_count": int(self._unread.get(_account_key(peer_id), 0)),
            "top_message": 0,
            "desktop_shim": True,
        }

    def getUnreadCount(self, peer_id):
        return int(self._unread.get(_account_key(peer_id), 0))

    # ---- action wrappers --------------------------------------------------
    def putUser(self, user, from_cache=False):
        if not isinstance(user, dict):
            return False
        key = _account_key(user.get("id", 0))
        base = self.getUser(key)
        base.update(user)
        self._users[key] = base
        return True

    def putChat(self, chat, from_cache=False):
        if not isinstance(chat, dict):
            return False
        key = _account_key(chat.get("id", 0))
        base = self.getChat(key)
        base.update(chat)
        self._chats[key] = base
        return True

    def markAsRead(self, peer_id, max_id):
        self._unread[_account_key(peer_id)] = 0
        return True

    def setUnreadCount(self, peer_id, count):
        try:
            self._unread[_account_key(peer_id)] = max(0, int(count))
        except (TypeError, ValueError):
            self._unread[_account_key(peer_id)] = 0
        return True

    def __getattr__(self, name):
        return lambda *args, **kwargs: None


class SendMessagesHelper(metaclass=_ShimMeta):
    """Per-account stand-in for ``org.telegram.messenger.SendMessagesHelper``."""

    _instances = {}

    class SendMessageParams:
        def __init__(self, peer=0, message="", caption="", entities=None,
                     replyToMsg=None, replyToTopMsg=None):
            self.peer = peer
            self.message = message
            self.caption = caption
            self.entities = [] if entities is None else entities
            self.replyToMsg = replyToMsg
            self.replyToTopMsg = replyToTopMsg

        @classmethod
        def of(cls, *args, **kwargs):
            return cls(**kwargs)

    def __init__(self, account=0):
        self.account = _account_key(account)
        self._sent = []

    @classmethod
    def getInstance(cls, account=0):
        key = _account_key(account)
        instance = cls._instances.get(key)
        if instance is None:
            instance = cls(key)
            cls._instances[key] = instance
        return instance

    # ---- action wrappers --------------------------------------------------
    def sendMessage(self, peer_id, message="", **kwargs):
        record = {
            "ok": True,
            "peer_id": _account_key(peer_id),
            "message": str(message),
            "msg_id": 0,
            "reply_to": _account_key(kwargs.get("reply_to", 0)),
            "silent": bool(kwargs.get("silent", False)),
            "queued": False,
            "desktop_shim": True,
        }
        self._sent.append(record)
        return record

    def sendTyping(self, peer_id, action="typing"):
        return {
            "ok": True,
            "peer_id": _account_key(peer_id),
            "action": str(action),
            "desktop_shim": True,
        }

    def editMessage(self, peer_id, message_id, text):
        return {
            "ok": True,
            "peer_id": _account_key(peer_id),
            "msg_id": _account_key(message_id),
            "message": str(text),
            "desktop_shim": True,
        }

    def deleteMessage(self, peer_id, message_id):
        return {
            "ok": True,
            "peer_id": _account_key(peer_id),
            "msg_id": _account_key(message_id),
            "desktop_shim": True,
        }

    # ---- read wrapper -----------------------------------------------------
    def getSentMessages(self):
        return list(self._sent)

    def __getattr__(self, name):
        return lambda *args, **kwargs: None


class ConnectionsManager(metaclass=_ShimMeta):
    """Per-account stand-in for ``org.telegram.messenger.ConnectionsManager``."""

    _instances = {}

    def __init__(self, account=0):
        self.account = _account_key(account)

    @classmethod
    def getInstance(cls, account=0):
        key = _account_key(account)
        instance = cls._instances.get(key)
        if instance is None:
            instance = cls(key)
            cls._instances[key] = instance
        return instance

    def sendRequest(self, req, on_complete=None, *args, **kwargs):
        return 0

    def cancelRequest(self, req_id, notify_server=True):
        return None

    def getCurrentTime(self):
        import time
        return int(time.time())

    def getCurrentDatacenterId(self):
        return 2

    def __getattr__(self, name):
        return lambda *args, **kwargs: None


class _ApplicationContextProxy:
    def getFilesDir(self):
        from file_utils import get_files_dir

        class _Dir:
            def __init__(self, p):
                self._p = p
            def getAbsolutePath(self):
                return self._p
            def __str__(self):
                return self._p

        return _Dir(get_files_dir())

    def getCacheDir(self):
        from file_utils import get_cache_dir

        class _Dir:
            def __init__(self, p):
                self._p = p
            def getAbsolutePath(self):
                return self._p
            def __str__(self):
                return self._p

        return _Dir(get_cache_dir())

    def getPackageName(self):
        return "com.exteragram.messenger"

    def getSystemService(self, name):
        return None

    def __getattr__(self, name):
        return lambda *args, **kwargs: None


class ApplicationLoader:
    """Stand-in for ``org.telegram.messenger.ApplicationLoader``."""

    applicationContext = _ApplicationContextProxy()
    applicationHandler = None

    @classmethod
    def getFilesDirFixed(cls):
        return cls.applicationContext.getFilesDir()


class AndroidUtilities:
    """Stand-in for ``org.telegram.messenger.AndroidUtilities``."""

    @staticmethod
    def addToClipboard(text) -> bool:
        from android_utils import copy_to_clipboard
        return copy_to_clipboard(str(text))

    @staticmethod
    def dp(value) -> int:
        try:
            return int(round(float(value)))
        except (TypeError, ValueError):
            return 0

    @staticmethod
    def dpf2(value) -> float:
        try:
            return float(value)
        except (TypeError, ValueError):
            return 0.0

    @staticmethod
    def runOnUIThread(runnable, delay=0):
        from android_utils import run_on_ui_thread
        if callable(runnable):
            return run_on_ui_thread(runnable, delay)
        run_fn = getattr(runnable, "run", None)
        if callable(run_fn):
            return run_on_ui_thread(run_fn, delay)
        return None

    @staticmethod
    def cancelRunOnUIThread(runnable):
        return None

    @staticmethod
    def isTablet() -> bool:
        return True

    @staticmethod
    def showKeyboard(view):
        return False

    @staticmethod
    def hideKeyboard(view):
        return False


class _LocaleInfo:
    def __init__(self, code: str):
        self.shortName = code
        self.pluralLangCode = code
        self.baseLangCode = code
        self.name = "Russian" if code == "ru" else ("German" if code == "de" else "English")
        self.nameEnglish = self.name


class LocaleController:
    """Stand-in for ``org.telegram.messenger.LocaleController``."""

    _instance = None

    @classmethod
    def getInstance(cls):
        if cls._instance is None:
            cls._instance = cls()
        return cls._instance

    def getCurrentLocaleInfo(self):
        code = "en"
        mod = _native_mod()
        if mod is not None and hasattr(mod, "_native_ui_language"):
            try:
                code = str(mod._native_ui_language() or "en")
            except Exception:
                code = "en"
        return _LocaleInfo(code)

    @staticmethod
    def getString(key, res_id=None):
        return str(key or "")

    @staticmethod
    def formatString(key, res_id=None, *args):
        return str(key or "")

    def __getattr__(self, name):
        return lambda *args, **kwargs: ""


class NotificationCenter(metaclass=_ShimMeta):
    """Stand-in for ``org.telegram.messenger.NotificationCenter``."""

    chatInfoDidLoad = 1
    dialogDeleted = 2
    didReceiveNewMessages = 3
    messagesDidLoad = 4
    userInfoDidLoad = 5
    didUpdateConnectionState = 6
    didSetNewTheme = 7
    currentUserPremiumStatusChanged = 8
    mainUserInfoChanged = 9
    didUpdateMessagesViews = 10
    dialogsNeedReload = 11
    updateInterfaces = 12
    didSetPasscode = 13
    fileLoaded = 14
    fileLoadFailed = 15

    _instances = {}
    _global = None

    def __init__(self, account=0):
        self.account = _account_key(account)
        self._observers = {}

    @classmethod
    def getInstance(cls, account=0):
        key = _account_key(account)
        inst = cls._instances.get(key)
        if inst is None:
            inst = cls(key)
            cls._instances[key] = inst
        return inst

    @classmethod
    def getGlobalInstance(cls):
        if cls._global is None:
            cls._global = cls(-1)
        return cls._global

    def addObserver(self, observer, event_id):
        self._observers.setdefault(event_id, []).append(observer)

    def removeObserver(self, observer, event_id):
        lst = self._observers.get(event_id)
        if lst and observer in lst:
            lst.remove(observer)

    def postNotificationName(self, event_id, *args):
        for obs in list(self._observers.get(event_id, [])):
            fn = getattr(obs, "didReceivedNotification", None)
            if callable(fn):
                try:
                    fn(event_id, self.account, args)
                except Exception:
                    pass


class Browser:
    """Stand-in for ``org.telegram.messenger.browser.Browser``."""

    @staticmethod
    def openUrl(context, url, *args, **kwargs) -> bool:
        target = str(url or "")
        if not target:
            return False
        mod = _native_mod()
        if mod is not None and hasattr(mod, "_native_open_url"):
            try:
                return bool(mod._native_open_url(target))
            except Exception:
                pass
        return False

    @staticmethod
    def openUrlPreferringInternalBrowser(context, url, *args, **kwargs) -> bool:
        return Browser.openUrl(context, url)


class _DummySingleton(metaclass=_ShimMeta):
    @classmethod
    def getInstance(cls, *args, **kwargs):
        return cls()

    def __getattr__(self, name):
        return lambda *args, **kwargs: None


class SharedConfig(_DummySingleton):
    pass


class MediaController(_DummySingleton):
    pass


class ChatObject(_DummySingleton):
    @staticmethod
    def isChannel(chat):
        return False


class MessageObject(_DummySingleton):
    pass


class FileLoader(_DummySingleton):
    pass


class ImageLocation(_DummySingleton):
    pass


class Utilities(_DummySingleton):
    pass


__all__ = [
    "UserConfig",
    "MessagesController",
    "SendMessagesHelper",
    "ConnectionsManager",
    "ApplicationLoader",
    "AndroidUtilities",
    "LocaleController",
    "NotificationCenter",
    "Browser",
    "SharedConfig",
    "MediaController",
    "ChatObject",
    "MessageObject",
    "FileLoader",
    "ImageLocation",
    "Utilities",
    "DESKTOP_SHIM",
]
