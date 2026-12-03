// Spark Desktop - AccountId-isolated Unified Multi-Account Unread Inbox adapter.
#include "spark/features/spark_unified_inbox.h"

#include "spark/spark_i18n.h"

#include <QtCore/QDateTime>

#include <algorithm>
#include <array>

#if defined(SPARK_DESKTOP_BUILD)
#include "core/application.h"
#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "ui/painter.h"
#include "ui/userpic_view.h"
#include <QtGui/QPainter>
#endif // SPARK_DESKTOP_BUILD

namespace Spark::UnifiedInbox {
namespace {

constexpr std::array<uint32_t, 6> kMutedChipPalette = {
	0x5865F2u, // Indigo
	0x2D9D78u, // Emerald
	0xD97706u, // Amber
	0x0284C7u, // Sky
	0x9333EAu, // Violet
	0xE11D48u, // Rose
};

[[nodiscard]] QString MakeInitials(const QString &name) {
	const auto parts = name.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
	if (parts.isEmpty()) {
		return QStringLiteral("?");
	}
	if (parts.size() == 1) {
		return parts.front().left(2).toUpper();
	}
	return (parts[0].left(1) + parts[1].left(1)).toUpper();
}

[[nodiscard]] QString FormatShortTime(qint64 unixSecs) {
	if (unixSecs <= 0) {
		return QString();
	}
	const QDateTime dt = QDateTime::fromSecsSinceEpoch(unixSecs);
	const QDate today = QDate::currentDate();
	if (dt.date() == today) {
		return dt.toString(QStringLiteral("HH:mm"));
	}
	if (dt.date().daysTo(today) < 7) {
		return dt.toString(QStringLiteral("ddd"));
	}
	return dt.toString(QStringLiteral("dd.MM"));
}

} // namespace

QColor deterministicAccountColor(AccountId accountId) {
	const auto idx = static_cast<std::size_t>(accountId % kMutedChipPalette.size());
	const uint32_t rgb = kMutedChipPalette[idx];
	return QColor(
		int((rgb >> 16) & 0xFFu),
		int((rgb >> 8) & 0xFFu),
		int(rgb & 0xFFu));
}

Snapshot collectSnapshots(
		AccountId activeAccountId,
		bool includeMuted,
		int maxEntries) {
	Snapshot out;
#if defined(SPARK_DESKTOP_BUILD)
	if (!Core::IsAppLaunched()) {
		return out;
	}
	for (const auto &accEntry : Core::App().domain().accounts()) {
		if (!accEntry.account || !accEntry.account->sessionExists()) {
			continue;
		}
		auto &session = accEntry.account->session();
		const auto user = session.user();
		if (!user) {
			continue;
		}
		const auto accId = static_cast<AccountId>(session.userId().bare);
		const QString uname = user->username();
		const QString accName = uname.isEmpty()
			? user->name()
			: QStringLiteral("%1 (@%2)").arg(user->name(), uname);
		const QString shortTag = uname.isEmpty()
			? user->name().left(12)
			: (QLatin1Char('@') + uname.left(12));
		const QColor chipColor = deterministicAccountColor(accId);

		AccountTag tag;
		tag.accountId = accId;
		tag.displayName = accName;
		tag.shortTag = shortTag;
		tag.chipColor = chipColor;
		tag.isActive = (accId == activeAccountId);

		const auto list = session.data().chatsList();
		if (list) {
			for (const auto &row : list->indexed()->all()) {
				const auto history = row->history();
				if (!history || !history->peer) {
					continue;
				}
				const auto unreadState = history->chatListUnreadState();
				int unread = unreadState.messages + unreadState.messagesMuted;
				if (unread <= 0
					&& history->unreadCountKnown()
					&& history->unreadCount() > 0) {
					unread = history->unreadCount();
				}
				const int mentions = unreadState.mentions;
				const int reactions = unreadState.reactions + unreadState.reactionsMuted;
				const bool marked = (unreadState.marks + unreadState.marksMuted) > 0
					|| history->unreadMark();
				if (unread <= 0 && mentions <= 0 && reactions <= 0 && !marked) {
					continue;
				}
				const bool isMuted = history->muted()
					|| (unreadState.messages == 0
						&& unreadState.marks == 0
						&& unreadState.mentions == 0
						&& unreadState.reactions == 0);
				if (isMuted && !includeMuted && mentions <= 0) {
					continue;
				}

				InboxEntry item;
				item.accountId = accId;
				item.peerId = static_cast<PeerId>(history->peer->id.value);
				item.accountName = accName;
				item.accountShortTag = shortTag;
				item.accountChipColor = chipColor;
				item.peerTitle = history->peer->name();
				item.peerInitials = MakeInitials(item.peerTitle);
				{
					history->peer->loadUserpic();
					auto userpicView = history->peer->createUserpicView();
					const int logicalSize = 40;
					const int dpr = std::max(1, style::DevicePixelRatio());
					QImage avatar(logicalSize * dpr, logicalSize * dpr, QImage::Format_ARGB32_Premultiplied);
					avatar.setDevicePixelRatio(dpr);
					avatar.fill(Qt::transparent);
					{
						QPainter ap(&avatar);
						PainterHighQualityEnabler hq(ap);
						history->peer->paintUserpic(
							ap,
							userpicView,
							{ .position = QPoint(0, 0), .size = logicalSize });
					}
					item.peerAvatar = std::move(avatar);
				}
				item.unreadCount = (unread > 0) ? unread : (marked ? 1 : 0);
				item.unreadMentions = mentions;
				item.unreadReactions = reactions;
				item.muted = isMuted;
				item.isChannel = history->peer->isChannel() && !history->peer->isMegagroup();
				item.fromActiveAccount = (accId == activeAccountId);

				if (const auto last = history->lastMessage()) {
					item.sortTimestamp = static_cast<qint64>(last->date());
					item.timeText = FormatShortTime(item.sortTimestamp);
					QString text = last->originalText().text.simplified();
					if (text.isEmpty()) {
						text = Spark::Tr("[Media attachment]", "[Медиавложение]", "[Medienanhang]");
					}
					item.previewText = text.left(140);
				}

				tag.unreadChats += 1;
				out.entries.push_back(std::move(item));
			}
		}
		out.accounts.push_back(std::move(tag));
	}

	std::sort(out.entries.begin(), out.entries.end(), [](const InboxEntry &a, const InboxEntry &b) {
		const bool aMention = (a.unreadMentions > 0);
		const bool bMention = (b.unreadMentions > 0);
		if (aMention != bMention) {
			return aMention > bMention;
		}
		if (a.sortTimestamp != b.sortTimestamp) {
			return a.sortTimestamp > b.sortTimestamp;
		}
		return a.unreadCount > b.unreadCount;
	});
	if (maxEntries > 0 && out.entries.size() > maxEntries) {
		out.entries.resize(maxEntries);
	}
#else
	Q_UNUSED(activeAccountId);
	Q_UNUSED(includeMuted);
	Q_UNUSED(maxEntries);
#endif
	return out;
}

Snapshot buildPreviewSnapshot() {
	Snapshot s;
	s.accounts = {
		{ 101, QStringLiteral("Personal (@shur1v)"), QStringLiteral("@shur1v"), deterministicAccountColor(101), 2, true },
		{ 202, QStringLiteral("Work (@spark_dev)"), QStringLiteral("@spark_dev"), deterministicAccountColor(202), 2, false },
	};
	s.entries = {
		{ 202, 1, QStringLiteral("Work (@spark_dev)"), QStringLiteral("@spark_dev"), deterministicAccountColor(202),
			QStringLiteral("Core Design Team"), QStringLiteral("CD"),
			Spark::Tr("@spark_dev can you review the composer radius PR before 18:00?",
				"@spark_dev посмотришь PR по скруглению композера до 18:00?",
				"@spark_dev kannst du den Composer-PR vor 18:00 prüfen?"),
			QStringLiteral("14:22"), 1004, 5, 1, 0, false, false, false },
		{ 101, 2, QStringLiteral("Personal (@shur1v)"), QStringLiteral("@shur1v"), deterministicAccountColor(101),
			QStringLiteral("Алексей"), QStringLiteral("АЛ"),
			Spark::Tr("Sent the updated wallpaper test clip, check how smooth 24fps looks.",
				"Скинул тестовую гифку для обоев, проверь как плавно идёт через FFmpeg.",
				"Habe das Test-GIF geschickt, schau mal wie flüssig 24fps laufen."),
			QStringLiteral("14:15"), 1003, 2, 0, 1, false, false, true },
		{ 202, 3, QStringLiteral("Work (@spark_dev)"), QStringLiteral("@spark_dev"), deterministicAccountColor(202),
			QStringLiteral("Release Channel"), QStringLiteral("RC"),
			Spark::Tr("Build v3.1 candidate staged cleanly with 0 warnings.",
				"Сборка v3.1 прошла чисто, все 18 моделей и 10 шрифтов проверены.",
				"Build v3.1 erfolgreich erstellt, alle Prüfungen bestanden."),
			QStringLiteral("13:48"), 1002, 12, 0, 0, true, true, false },
		{ 101, 4, QStringLiteral("Personal (@shur1v)"), QStringLiteral("@shur1v"), deterministicAccountColor(101),
			QStringLiteral("Заметки"), QStringLiteral("ЗА"),
			Spark::Tr("JetBrains Mono + Inter Cyrillic verified on Windows 11.",
				"Шрифты Inter + JetBrains Mono с кириллицей проверены на Windows 11.",
				"Inter + JetBrains Mono mit Kyrillisch unter Windows 11 geprüft."),
			QStringLiteral("12:05"), 1001, 1, 0, 0, false, false, true },
	};
	return s;
}

} // namespace Spark::UnifiedInbox
