// Spark Desktop - AccountId-isolated Unified Multi-Account Unread Inbox data adapter.
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <cstdint>

namespace Spark::UnifiedInbox {

struct AccountTag final {
	AccountId accountId = 0;
	QString displayName;
	QString shortTag;
	QColor chipColor;
	int unreadChats = 0;
	bool isActive = false;
};

struct InboxEntry final {
	AccountId accountId = 0;
	PeerId peerId = 0;
	QString accountName;
	QString accountShortTag;
	QColor accountChipColor;
	QString peerTitle;
	QString peerInitials;
	QString previewText;
	QString timeText;
	qint64 sortTimestamp = 0;
	int unreadCount = 0;
	int unreadMentions = 0;
	int unreadReactions = 0;
	bool muted = false;
	bool isChannel = false;
	bool fromActiveAccount = false;
	QImage peerAvatar;
};

struct Snapshot final {
	QVector<AccountTag> accounts;
	QVector<InboxEntry> entries;
};

[[nodiscard]] QColor deterministicAccountColor(AccountId accountId);
[[nodiscard]] Snapshot collectSnapshots(
	AccountId activeAccountId,
	bool includeMuted = false,
	int maxEntries = 200);
[[nodiscard]] Snapshot buildPreviewSnapshot();

} // namespace Spark::UnifiedInbox
