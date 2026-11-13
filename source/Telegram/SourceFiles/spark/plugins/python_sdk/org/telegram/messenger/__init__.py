"""Spark Desktop - ``org.telegram.messenger`` controller shim (SDK 1.4.3.10).

DESKTOP SHIM. Android-oriented (Profile B) exteraGram plugins call
``UserConfig.getInstance(account)``, ``MessagesController.getInstance(account)``
and ``SendMessagesHelper.getInstance(account)`` to read state or perform
actions. On Desktop there is no JVM/Telegram core, so these controllers return
safe, fully-formed placeholder data structures (dicts/lists/ints/bools) and
never make external calls, never raise on missing data and never mutate the
network. Return values are intentionally functional so plugin code that reads
``user['id']`` or iterates ``get_dialogs()`` keeps working unchanged.
"""

from __future__ import annotations

DESKTOP_SHIM = True


def _account_key(account):
    try:
        return int(account)
    except (TypeError, ValueError):
        return 0


class UserConfig:
    """Per-account stand-in for ``org.telegram.messenger.UserConfig``."""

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

    # ---- read wrappers ----------------------------------------------------
    def getClientUserId(self):
        return int(self._client_user_id)

    def getCurrentUser(self):
        return dict(self._current_user)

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


class MessagesController:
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
    def putUser(self, user):
        if not isinstance(user, dict):
            return False
        key = _account_key(user.get("id", 0))
        base = self.getUser(key)
        base.update(user)
        self._users[key] = base
        return True

    def putChat(self, chat):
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


class SendMessagesHelper:
    """Per-account stand-in for ``org.telegram.messenger.SendMessagesHelper``."""

    _instances = {}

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
    def sendMessage(self, peer_id, message, **kwargs):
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


__all__ = [
    "UserConfig",
    "MessagesController",
    "SendMessagesHelper",
    "DESKTOP_SHIM",
]
