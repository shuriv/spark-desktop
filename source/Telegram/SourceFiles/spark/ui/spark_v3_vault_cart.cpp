// Spark Desktop 3.0 - Anti-Delete & TTL Media Vault (#1),
// Multi-Chat Quote Cart (#2), Floating Scratchpad (#3),
// and Screen Region OCR & Translator (#6).
#include "spark/ui/spark_v3_vault_cart.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"
#include "spark/ui/spark_nextgen_ui.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_chat_participant_status.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "spark/ui/spark_ui_helpers.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <sqlite3.h>

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QSettings>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QCursor>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <QtWidgets/QTextEdit>

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace Spark::Ui {
namespace {

enum class VaultEntryKind {
	DeletedMessage = 0,
	TtlMedia = 1,
	EditRevision = 2,
};

struct VaultRow {
	VaultEntryKind kind = VaultEntryKind::DeletedMessage;
	PeerId peerId = 0;
	MsgId msgId = 0;
	qint64 timestamp = 0;
	QString peerTitle;
	QString text;
	QString currentText; // populated for edits if live message still loaded
	QString mediaPath;
	qint64 mediaBytes = 0;
};

[[nodiscard]] QString FormatVaultTime(qint64 unixSec) {
	if (unixSec <= 0) {
		return QString();
	}
	return QLocale().toString(
		QDateTime::fromSecsSinceEpoch(unixSec).toLocalTime(),
		QLocale::ShortFormat);
}

[[nodiscard]] QString FormatBytesReadable(qint64 bytes) {
	if (bytes < 1024) {
		return QStringLiteral("%1 B").arg(bytes);
	}
	const double kb = double(bytes) / 1024.0;
	if (kb < 1024.0) {
		return QStringLiteral("%1 KB").arg(QString::number(kb, 'f', 1));
	}
	const double mb = kb / 1024.0;
	if (mb < 1024.0) {
		return QStringLiteral("%1 MB").arg(QString::number(mb, 'f', 1));
	}
	return QStringLiteral("%1 GB").arg(QString::number(mb / 1024.0, 'f', 2));
}

[[nodiscard]] std::vector<VaultRow> QueryVaultRows(
		AccountId accountId,
		PeerId filterPeerId,
		int limit = 250) {
	std::vector<VaultRow> rows;
	if (accountId == 0 || !StorageQueue::instance().isMounted()) {
		return rows;
	}
	StorageQueue::instance().flush();
	rows = Database::instance().withHandle<std::vector<VaultRow>>([accountId, filterPeerId, limit](sqlite3 *db) {
		std::vector<VaultRow> out;
		if (!db) {
			return out;
		}
		// 1. Deleted messages & TTL media
		{
			const char *sql = (filterPeerId != 0)
				? "SELECT peer_id, msg_id, deleted_at, is_ttl_expired, text_plain, media_path "
				  "FROM spark_deleted_messages WHERE account_id = ? AND peer_id = ? "
				  "ORDER BY deleted_at DESC LIMIT ?;"
				: "SELECT peer_id, msg_id, deleted_at, is_ttl_expired, text_plain, media_path "
				  "FROM spark_deleted_messages WHERE account_id = ? "
				  "ORDER BY deleted_at DESC LIMIT ?;";
			sqlite3_stmt *stmt = nullptr;
			if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK && stmt) {
				int idx = 1;
				sqlite3_bind_int64(stmt, idx++, static_cast<sqlite3_int64>(accountId));
				if (filterPeerId != 0) {
					sqlite3_bind_int64(stmt, idx++, static_cast<sqlite3_int64>(filterPeerId));
				}
				sqlite3_bind_int(stmt, idx++, limit);
				while (sqlite3_step(stmt) == SQLITE_ROW) {
					VaultRow r;
					r.peerId = static_cast<PeerId>(sqlite3_column_int64(stmt, 0));
					r.msgId = static_cast<MsgId>(sqlite3_column_int64(stmt, 1));
					r.timestamp = static_cast<qint64>(sqlite3_column_int64(stmt, 2));
					const bool isTtl = sqlite3_column_int(stmt, 3) != 0;
					const auto *txt = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 4));
					const auto *mp = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 5));
					r.text = txt ? QString::fromUtf8(txt) : QString();
					r.mediaPath = mp ? QString::fromUtf8(mp) : QString();
					if (!r.mediaPath.isEmpty() && QFileInfo::exists(r.mediaPath)) {
						r.mediaBytes = QFileInfo(r.mediaPath).size();
					}
					r.kind = isTtl ? VaultEntryKind::TtlMedia : VaultEntryKind::DeletedMessage;
					out.push_back(std::move(r));
				}
				sqlite3_finalize(stmt);
			}
		}
		// 2. Edited message revisions
		{
			const char *sql = (filterPeerId != 0)
				? "SELECT peer_id, msg_id, edit_date, old_text, old_media_path "
				  "FROM spark_edited_revisions WHERE account_id = ? AND peer_id = ? "
				  "ORDER BY edit_date DESC LIMIT ?;"
				: "SELECT peer_id, msg_id, edit_date, old_text, old_media_path "
				  "FROM spark_edited_revisions WHERE account_id = ? "
				  "ORDER BY edit_date DESC LIMIT ?;";
			sqlite3_stmt *stmt = nullptr;
			if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK && stmt) {
				int idx = 1;
				sqlite3_bind_int64(stmt, idx++, static_cast<sqlite3_int64>(accountId));
				if (filterPeerId != 0) {
					sqlite3_bind_int64(stmt, idx++, static_cast<sqlite3_int64>(filterPeerId));
				}
				sqlite3_bind_int(stmt, idx++, limit);
				while (sqlite3_step(stmt) == SQLITE_ROW) {
					VaultRow r;
					r.kind = VaultEntryKind::EditRevision;
					r.peerId = static_cast<PeerId>(sqlite3_column_int64(stmt, 0));
					r.msgId = static_cast<MsgId>(sqlite3_column_int64(stmt, 1));
					r.timestamp = static_cast<qint64>(sqlite3_column_int64(stmt, 2));
					const auto *txt = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 3));
					const auto *mp = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 4));
					r.text = txt ? QString::fromUtf8(txt) : QString();
					r.mediaPath = mp ? QString::fromUtf8(mp) : QString();
					if (!r.mediaPath.isEmpty() && QFileInfo::exists(r.mediaPath)) {
						r.mediaBytes = QFileInfo(r.mediaPath).size();
					}
					out.push_back(std::move(r));
				}
				sqlite3_finalize(stmt);
			}
		}
		std::sort(out.begin(), out.end(), [](const VaultRow &a, const VaultRow &b) {
			return a.timestamp > b.timestamp;
		});
		if (int(out.size()) > limit) {
			out.resize(static_cast<std::size_t>(limit));
		}
		return out;
	});
	return rows;
}

// ---------------------------------------------------------------------------
// #2 Multi-Chat Quote Cart State
// ---------------------------------------------------------------------------
struct QuoteCartItem {
	AccountId accountId = 0;
	PeerId peerId = 0;
	MsgId msgId = 0;
	QString peerTitle;
	QString senderName;
	QString text;
	TimeId date = 0;
};

struct QuoteCartStore {
	std::mutex mutex;
	std::vector<QuoteCartItem> items;
	rpl::event_stream<int> countChanged;
};

QuoteCartStore &CartStore() {
	static QuoteCartStore s;
	return s;
}

[[nodiscard]] QString FormatCartSummary(
		const std::vector<QuoteCartItem> &items,
		int formatMode) {
	QStringList out;
	for (std::size_t i = 0; i < items.size(); ++i) {
		const auto &it = items[i];
		const auto ts = FormatVaultTime(it.date);
		if (formatMode == 0) {
			// Clean Digest
			out.push_back(QStringLiteral("• [%1] %2 (%3):\n%4")
				.arg(it.peerTitle, it.senderName, ts, it.text));
		} else if (formatMode == 1) {
			// Quoted Markdown
			auto quoted = it.text;
			quoted.replace(QLatin1Char('\n'), QStringLiteral("\n> "));
			out.push_back(QStringLiteral("**%1** · %2 (%3)\n> %4")
				.arg(it.senderName, it.peerTitle, ts, quoted));
		} else {
			// Compact Plain List
			out.push_back(QStringLiteral("%1. %2: %3")
				.arg(i + 1)
				.arg(it.senderName, it.text.simplified()));
		}
	}
	return out.join(QStringLiteral("\n\n"));
}

// ---------------------------------------------------------------------------
// #3 Floating Always-on-Top Scratchpad Widget (RpWidget, NOT QDialog)
// ---------------------------------------------------------------------------
[[nodiscard]] QString LoadScratchpadText() {
	if (StorageQueue::instance().isMounted()) {
		const auto bytes = Storage::archiveMeta(QStringLiteral("spark_scratchpad_v1"));
		if (!bytes.isEmpty()) {
			return QString::fromUtf8(bytes);
		}
	}
	QSettings s;
	return s.value(QStringLiteral("Spark/ScratchpadText")).toString();
}

void SaveScratchpadText(const QString &text) {
	if (StorageQueue::instance().isMounted()) {
		Storage::setArchiveMeta(QStringLiteral("spark_scratchpad_v1"), text.toUtf8());
	}
	QSettings s;
	s.setValue(QStringLiteral("Spark/ScratchpadText"), text);
}

class FloatingScratchpadWidget final : public ::Ui::RpWidget {
public:
	explicit FloatingScratchpadWidget(Window::SessionController *controller)
	: ::Ui::RpWidget(nullptr)
	, _controller(base::make_weak(controller))
	, _saveTimer([this] { flushSave(); }) {
		setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
		setAttribute(Qt::WA_DeleteOnClose, false);
		setMinimumSize(360, 290);
		resize(410, 340);

		QSettings s;
		_alwaysOnTop = s.value(QStringLiteral("Spark/ScratchpadAlwaysOnTop"), true).toBool();
		_opacityPercent = std::clamp(
			s.value(QStringLiteral("Spark/ScratchpadOpacity"), 94).toInt(),
			55,
			100);
		setWindowFlag(Qt::WindowStaysOnTopHint, _alwaysOnTop);
		setWindowOpacity(double(_opacityPercent) / 100.0);

		const auto root = ::Ui::CreateChild<::Ui::VerticalLayout>(this);
		_root = root;

		// Header strip (draggable)
		const auto header = root->add(
			object_ptr<::Ui::RpWidget>(root));
		header->setMinimumHeight(40);
		header->setMaximumHeight(40);
		header->paintOn([=](QPainter &p) {
			p.fillRect(header->rect(), st::windowBgOver);
			p.setPen(st::windowBoldFg);
			p.setFont(st::semiboldFont);
			p.drawText(
				QRect(14, 0, header->width() - 90, header->height()),
				Qt::AlignVCenter | Qt::AlignLeft,
				Spark::Tr(
					"Spark Scratchpad (Ctrl+Shift+N)",
					"Блокнот Spark (Ctrl+Shift+N)",
					"Spark-Notizblock (Ctrl+Shift+N)"));
		});
		const auto closeBtn = ::Ui::CreateChild<::Ui::RoundButton>(
			header,
			rpl::single(QStringLiteral("✕")),
			st::defaultBoxButton);
		closeBtn->setClickedCallback([this] {
			flushSave();
			hide();
		});
		header->sizeValue() | rpl::on_next([closeBtn](QSize sz) {
			closeBtn->move(sz.width() - closeBtn->width() - 6, (sz.height() - closeBtn->height()) / 2);
		}, header->lifetime());

		// Text editor
		_editor = root->add(
			object_ptr<::Ui::InputField>(
				root,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Quick encrypted notes, drafts, snippets…",
					"Быстрые зашифрованные заметки и черновики…",
					"Schnelle verschlüsselte Notizen & Entwürfe…"),
				LoadScratchpadText()),
			QMargins(12, 8, 12, 6));
		_editor->setMinHeight(150);
		_editor->setMaxHeight(360);

		_statsLabel = root->add(
			object_ptr<::Ui::FlatLabel>(root, QString(), st::boxDividerLabel),
			QMargins(12, 0, 12, 4));

		const auto updateStats = [this] {
			const auto txt = _editor->getLastText();
			const auto words = txt.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).size();
			_statsLabel->setText(Spark::Tr(
				"%1 chars · %2 words · Auto-saved",
				"%1 симв. · %2 слов · Автосохранение",
				"%1 Zeichen · %2 Wörter · Automatisch gespeichert")
				.arg(txt.size())
				.arg(words));
		};
		updateStats();

		_editor->changes() | rpl::on_next([this, updateStats] {
			updateStats();
			_saveTimer.callOnce(450);
		}, _editor->lifetime());

		// Options row: Always on Top + Opacity
		const auto topCheck = root->add(
			object_ptr<::Ui::Checkbox>(
				root,
				Spark::Tr(
					"Always on Top",
					"Поверх всех окон",
					"Immer im Vordergrund"),
				_alwaysOnTop,
				st::defaultCheckbox),
			QMargins(12, 2, 12, 4));
		topCheck->checkedChanges() | rpl::on_next([this](bool on) {
			_alwaysOnTop = on;
			QSettings s;
			s.setValue(QStringLiteral("Spark/ScratchpadAlwaysOnTop"), on);
			setWindowFlag(Qt::WindowStaysOnTopHint, on);
			show();
			raise();
		}, topCheck->lifetime());

		const auto opacitySlider = root->add(
			object_ptr<::Ui::MediaSlider>(root, st::autoDownloadLimitSlider),
			QMargins(12, 0, 12, 6));
		opacitySlider->resize(st::autoDownloadLimitSlider.seekSize);
		opacitySlider->setAlwaysDisplayMarker(true);
		opacitySlider->setValue(double(_opacityPercent - 55) / 45.0);
		opacitySlider->setChangeProgressCallback([this](float64 v) {
			_opacityPercent = std::clamp(55 + int(std::llround(v * 45.0)), 55, 100);
			setWindowOpacity(double(_opacityPercent) / 100.0);
		});
		opacitySlider->setChangeFinishedCallback([this](float64 v) {
			_opacityPercent = std::clamp(55 + int(std::llround(v * 45.0)), 55, 100);
			setWindowOpacity(double(_opacityPercent) / 100.0);
			QSettings s;
			s.setValue(QStringLiteral("Spark/ScratchpadOpacity"), _opacityPercent);
		});

		// Action buttons row
		const auto sendActiveBtn = ::Settings::AddButtonWithIcon(
			root,
			Spark::TrValue(
				"Send to Active Chat",
				"Отправить в активный чат",
				"An aktiven Chat senden"),
			st::settingsButton,
			{ &st::menuIconSend });
		sendActiveBtn->setClickedCallback([this] {
			sendNoteToPeer(false);
		});

		const auto sendSavedBtn = ::Settings::AddButtonWithIcon(
			root,
			Spark::TrValue(
				"Send to Saved Messages",
				"Отправить в Избранное",
				"An Gespeicherte Nachrichten senden"),
			st::settingsButton,
			{ &st::menuIconFave });
		sendSavedBtn->setClickedCallback([this] {
			sendNoteToPeer(true);
		});

		sizeValue() | rpl::on_next([this](QSize sz) {
			if (_root) {
				_root->resizeToWidth(sz.width());
				_root->move(0, 0);
			}
		}, lifetime());
	}

	void setController(Window::SessionController *controller) {
		_controller = base::make_weak(controller);
	}

	void focusEditor() {
		if (_editor) {
			_editor->setFocusFast();
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.fillRect(rect(), st::windowBg);
		p.setPen(QPen(st::windowShadowFg, 1));
		p.drawRect(rect().adjusted(0, 0, -1, -1));
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && e->pos().y() <= 44) {
			_dragging = true;
			_dragOffset = e->globalPos() - frameGeometry().topLeft();
			e->accept();
			return;
		}
		::Ui::RpWidget::mousePressEvent(e);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging && (e->buttons() & Qt::LeftButton)) {
			move(e->globalPos() - _dragOffset);
			e->accept();
			return;
		}
		::Ui::RpWidget::mouseMoveEvent(e);
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		_dragging = false;
		::Ui::RpWidget::mouseReleaseEvent(e);
	}

	void keyPressEvent(QKeyEvent *e) override {
		if (e->key() == Qt::Key_Escape) {
			flushSave();
			hide();
			return;
		}
		::Ui::RpWidget::keyPressEvent(e);
	}

private:
	void flushSave() {
		if (_editor) {
			SaveScratchpadText(_editor->getLastText());
		}
	}

	void sendNoteToPeer(bool savedMessages) {
		const auto text = _editor ? _editor->getLastText().trimmed() : QString();
		if (text.isEmpty()) {
			return;
		}
		const auto ctrl = _controller.get();
		if (!ctrl) {
			QGuiApplication::clipboard()->setText(text);
			return;
		}
		PeerData *peer = savedMessages
			? static_cast<PeerData*>(ctrl->session().user().get())
			: ctrl->activeChatCurrent().peer();
		if (!peer) {
			peer = ctrl->session().user();
		}
		if (!peer || !Data::CanSendTexts(peer)) {
			ctrl->showToast(Spark::Tr(
				"Cannot send text to target chat.",
				"Нельзя отправить текст в выбранный чат.",
				"Text kann nicht an diesen Chat gesendet werden."));
			return;
		}
		auto message = Api::MessageToSend(
			Api::SendAction(ctrl->session().data().history(peer)));
		message.action.clearDraft = false;
		message.textWithTags = { text, {} };
		ctrl->session().api().sendMessage(std::move(message));
		ctrl->showToast(Spark::Tr(
			"Scratchpad note sent to %1.",
			"Заметка отправлена в %1.",
			"Notiz gesendet an %1.").arg(peer->name()));
	}

	base::weak_ptr<Window::SessionController> _controller;
	::Ui::VerticalLayout *_root = nullptr;
	::Ui::InputField *_editor = nullptr;
	::Ui::FlatLabel *_statsLabel = nullptr;
	base::Timer _saveTimer;
	bool _alwaysOnTop = true;
	int _opacityPercent = 94;
	bool _dragging = false;
	QPoint _dragOffset;
};

QPointer<FloatingScratchpadWidget> gScratchpad;

// ---------------------------------------------------------------------------
// #6 Screen Region OCR Selector Overlay (RpWidget, NOT QDialog)
// ---------------------------------------------------------------------------
class ScreenRegionOcrOverlay final : public ::Ui::RpWidget {
public:
	ScreenRegionOcrOverlay(
		Window::SessionController *controller,
		QPixmap desktopCapture,
		QRect screenGeometry)
	: ::Ui::RpWidget(nullptr)
	, _controller(base::make_weak(controller))
	, _capture(std::move(desktopCapture)) {
		setWindowFlags(
			Qt::FramelessWindowHint
			| Qt::WindowStaysOnTopHint
			| Qt::Tool);
		setAttribute(Qt::WA_DeleteOnClose, true);
		setCursor(Qt::CrossCursor);
		setMouseTracking(true);
		setGeometry(screenGeometry);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.drawPixmap(rect(), _capture);
		p.fillRect(rect(), QColor(0, 0, 0, 125));

		const auto sel = selectionRect();
		if (sel.width() > 2 && sel.height() > 2) {
			const auto dpr = _capture.devicePixelRatio();
			const QRectF srcRect(
				sel.x() * dpr,
				sel.y() * dpr,
				sel.width() * dpr,
				sel.height() * dpr);
			p.drawPixmap(QRectF(sel), _capture, srcRect);
			p.setPen(QPen(QColor(96, 165, 250), 2));
			p.drawRect(sel);

			const auto sizeText = QStringLiteral("%1 × %2")
				.arg(sel.width())
				.arg(sel.height());
			const QRect badge(sel.left(), std::max(4, sel.top() - 26), 92, 22);
			p.fillRect(badge, QColor(15, 23, 42, 220));
			p.setPen(Qt::white);
			p.drawText(badge, Qt::AlignCenter, sizeText);
		}

		// Top instruction banner
		const QRect banner((width() - 460) / 2, 18, 460, 34);
		QPainterPath bp;
		bp.addRoundedRect(banner, 10, 10);
		p.fillPath(bp, QColor(15, 23, 42, 225));
		p.setPen(Qt::white);
		p.setFont(st::semiboldFont);
		p.drawText(
			banner,
			Qt::AlignCenter,
			Spark::Tr(
				"Drag to select screen region for Offline OCR · ESC to cancel",
				"Выделите область экрана для офлайн OCR · ESC — отмена",
				"Bereich für Offline-OCR aufziehen · ESC zum Abbrechen"));
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_selecting = true;
			_origin = e->pos();
			_current = e->pos();
			update();
			return;
		}
		if (e->button() == Qt::RightButton) {
			close();
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_selecting) {
			_current = e->pos();
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _selecting) {
			_selecting = false;
			_current = e->pos();
			const auto sel = selectionRect();
			const auto ctrl = _controller.get();
			QImage cropped;
			if (sel.width() >= 8 && sel.height() >= 8) {
				const auto dpr = _capture.devicePixelRatio();
				const QRect phys(
					int(std::llround(sel.x() * dpr)),
					int(std::llround(sel.y() * dpr)),
					int(std::llround(sel.width() * dpr)),
					int(std::llround(sel.height() * dpr)));
				cropped = _capture.copy(phys.intersected(_capture.rect())).toImage();
			}
			close();
			if (!cropped.isNull()) {
				ShowImageOcrResultBox(ctrl, cropped, nullptr);
			}
		}
	}

	void keyPressEvent(QKeyEvent *e) override {
		if (e->key() == Qt::Key_Escape) {
			close();
		}
	}

private:
	[[nodiscard]] QRect selectionRect() const {
		if (!_selecting && _origin == _current) {
			return {};
		}
		return QRect(_origin, _current).normalized().intersected(rect());
	}

	base::weak_ptr<Window::SessionController> _controller;
	QPixmap _capture;
	bool _selecting = false;
	QPoint _origin;
	QPoint _current;
};

} // namespace

// ---------------------------------------------------------------------------
// #1 Anti-Delete & TTL Media Vault Gallery
// ---------------------------------------------------------------------------
void ShowAntiDeleteVaultBox(
		Window::SessionController *controller,
		PeerData *filterPeer) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);
	const auto accountId = static_cast<AccountId>(controller->session().userId().bare);
	const auto initialPeerId = filterPeer
		? static_cast<PeerId>(filterPeer->id.value)
		: PeerId(0);
	const auto initialPeerName = filterPeer ? filterPeer->name() : QString();

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct VaultState {
			std::vector<VaultRow> allRows;
			int typeFilter = 0; // 0=All, 1=Deleted, 2=TTL Media, 3=Edits
			PeerId peerFilter = 0;
			QString searchQuery;
			bool loading = true;
		};
		const auto state = box->lifetime().make_state<VaultState>();
		state->peerFilter = initialPeerId;

		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Anti-Delete & TTL Media Vault",
			"Хранилище удалённых и TTL-медиа",
			"Anti-Delete & TTL-Medien-Tresor"));

		const auto layout = box->verticalLayout();

		const auto summaryLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::TrValue(
					"Loading encrypted Spark archive…",
					"Загрузка зашифрованного архива Spark…",
					"Verschlüsseltes Spark-Archiv wird geladen…"),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto filterTabs = box->addRow(
			object_ptr<::Ui::SettingsSlider>(box, st::settingsSlider),
			st::settingsBigScalePadding);
		filterTabs->addSection(Spark::Tr("All", "Все", "Alle"));
		filterTabs->addSection(Spark::Tr("Deleted", "Удалённые", "Gelöscht"));
		filterTabs->addSection(Spark::Tr("TTL Media", "TTL-медиа", "TTL-Medien"));
		filterTabs->addSection(Spark::Tr("Edits", "Правки", "Bearbeitet"));
		filterTabs->setActiveSectionFast(0);

		const auto searchInput = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				Spark::TrValue(
					"Search deleted text, edits, or chat name…",
					"Поиск по удалённому тексту, правкам или чату…",
					"Gelöschten Text, Änderungen oder Chat suchen…"),
				QString()),
			st::boxRowPadding);

		const auto listWrap = layout->add(
			object_ptr<::Ui::VerticalLayout>(layout));

		const auto renderList = std::make_shared<Fn<void()>>();
		*renderList = [boxWeak = base::make_weak(box.get()), weakCtrl, state, summaryLabel, listWrap] {
			const auto strongBox = boxWeak.get();
			if (!strongBox) {
				return;
			}
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto q = state->searchQuery.trimmed();
			int shown = 0;
			int delCount = 0;
			int ttlCount = 0;
			int editCount = 0;
			qint64 mediaTotalBytes = 0;
			for (const auto &r : state->allRows) {
				if (r.kind == VaultEntryKind::DeletedMessage) ++delCount;
				else if (r.kind == VaultEntryKind::TtlMedia) ++ttlCount;
				else ++editCount;
				mediaTotalBytes += r.mediaBytes;
			}
			summaryLabel->setText(Spark::Tr(
				"Archive: %1 deleted · %2 TTL media · %3 edit diffs · %4 captured media",
				"Архив: %1 удал. · %2 TTL-медиа · %3 правок · %4 сохран. медиа",
				"Archiv: %1 gelöscht · %2 TTL-Medien · %3 Änderungen · %4 Medien")
				.arg(delCount)
				.arg(ttlCount)
				.arg(editCount)
				.arg(FormatBytesReadable(mediaTotalBytes)));

			for (const auto &r : state->allRows) {
				if (state->typeFilter == 1 && r.kind != VaultEntryKind::DeletedMessage) continue;
				if (state->typeFilter == 2 && r.kind != VaultEntryKind::TtlMedia) continue;
				if (state->typeFilter == 3 && r.kind != VaultEntryKind::EditRevision) continue;
				if (!q.isEmpty()
					&& !r.text.contains(q, Qt::CaseInsensitive)
					&& !r.peerTitle.contains(q, Qt::CaseInsensitive)
					&& !r.currentText.contains(q, Qt::CaseInsensitive)) {
					continue;
				}
				if (shown >= 60) {
					break;
				}
				++shown;

				const auto badge = (r.kind == VaultEntryKind::TtlMedia)
					? Spark::Tr("[TTL MEDIA]", "[TTL-МЕДИА]", "[TTL-MEDIEN]")
					: (r.kind == VaultEntryKind::EditRevision)
					? Spark::Tr("[EDITED]", "[ИЗМЕНЕНО]", "[BEARBEITET]")
					: Spark::Tr("[DELETED]", "[УДАЛЕНО]", "[GELÖSCHT]");

				const auto headerText = QStringLiteral("%1  %2 · %3 (#%4)")
					.arg(badge, r.peerTitle, FormatVaultTime(r.timestamp))
					.arg(r.msgId);
				listWrap->add(
					object_ptr<::Ui::FlatLabel>(
						listWrap,
						rpl::single(headerText),
						st::settingsExperimentalTitle),
					st::boxRowPadding);

				QString bodyText = r.text.trimmed();
				if (r.kind == VaultEntryKind::EditRevision && !r.currentText.isEmpty()) {
					bodyText = Spark::Tr(
						"Before: %1\nNow: %2",
						"Было: %1\nСтало: %2",
						"Vorher: %1\nJetzt: %2")
						.arg(r.text.left(280), r.currentText.left(280));
				} else if (bodyText.isEmpty()) {
					bodyText = !r.mediaPath.isEmpty()
						? (QFileInfo(r.mediaPath).fileName() + QStringLiteral(" (") + FormatBytesReadable(r.mediaBytes) + QLatin1Char(')'))
						: Spark::Tr("[Media / Empty]", "[Медиа / Пусто]", "[Medien / Leer]");
				}
				const auto bodyLbl = listWrap->add(
					object_ptr<::Ui::FlatLabel>(
						listWrap,
						rpl::single(bodyText.left(420)),
						st::boxLabel),
					st::boxRowPadding);
				bodyLbl->setSelectable(true);

				if (!r.mediaPath.isEmpty() && QFileInfo::exists(r.mediaPath)) {
					const auto openBtn = ::Settings::AddButtonWithIcon(
						listWrap,
						Spark::TrValue(
							"Open / Save Captured Media",
							"Открыть / сохранить медиа",
							"Gespeicherte Medien öffnen"),
						st::settingsButton,
						{ &st::menuIconPhoto });
					const auto mp = r.mediaPath;
					openBtn->setClickedCallback([mp] {
						QDesktopServices::openUrl(QUrl::fromLocalFile(mp));
					});
				}

				const auto jumpBtn = ::Settings::AddButtonWithIcon(
					listWrap,
					Spark::TrValue(
						"Jump to Chat / Copy Text",
						"Перейти в чат / Копировать",
						"Zum Chat springen / Kopieren"),
					st::settingsButtonLight,
					{ &st::menuIconChats });
				const auto pid = r.peerId;
				const auto mid = r.msgId;
				const auto copyTxt = r.text;
				jumpBtn->setClickedCallback([boxWeak, weakCtrl, pid, mid, copyTxt] {
					if (!copyTxt.isEmpty()) {
						QGuiApplication::clipboard()->setText(copyTxt);
					}
					if (const auto ctrl = weakCtrl.get()) {
						if (const auto peer = ctrl->session().data().peerLoaded(::PeerId(uint64(pid)))) {
							ctrl->showPeerHistory(
								peer,
								Window::SectionShow::Way::Forward,
								::MsgId(int64(mid)));
							if (const auto b = boxWeak.get()) {
								b->closeBox();
							}
							return;
						}
					}
					if (const auto b = boxWeak.get()) {
						b->showToast(Spark::Tr(
							"Text copied to clipboard.",
							"Текст скопирован в буфер обмена.",
							"Text in Zwischenablage kopiert."));
					}
				});

				::Ui::AddDivider(listWrap);
			}

			if (shown == 0) {
				listWrap->add(
					object_ptr<::Ui::FlatLabel>(
						listWrap,
						Spark::TrValue(
							"No captured deleted messages, TTL media, or edit revisions match this filter yet.",
							"По этому фильтру пока нет сохранённых удалённых сообщений, TTL-медиа или правок.",
							"Keine gespeicherten gelöschten Nachrichten, TTL-Medien oder Änderungen gefunden."),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
			if (strongBox->width() > 0) {
				listWrap->resizeToWidth(strongBox->width());
			}
		};

		const auto reloadVault = std::make_shared<Fn<void()>>();
		*reloadVault = [boxWeak = base::make_weak(box.get()), weakCtrl, state, accountId, renderList] {
			const auto strongBox = boxWeak.get();
			if (!strongBox) {
				return;
			}
			strongBox->showLoading(true);
			const auto pFilter = state->peerFilter;
			crl::async([boxWeak, weakCtrl, state, accountId, pFilter, renderList] {
				auto fetched = QueryVaultRows(accountId, pFilter, 250);
				crl::on_main(boxWeak, [boxWeak, weakCtrl, state, renderList, fetched = std::move(fetched)]() mutable {
					const auto b = boxWeak.get();
					if (!b) {
						return;
					}
					b->showLoading(false);
					if (const auto ctrl = weakCtrl.get()) {
						auto &data = ctrl->session().data();
						for (auto &row : fetched) {
							const auto tdPeer = ::PeerId(uint64(row.peerId));
							if (const auto p = data.peerLoaded(tdPeer)) {
								row.peerTitle = p->name();
							} else {
								row.peerTitle = QStringLiteral("Chat %1").arg(row.peerId);
							}
							if (row.kind == VaultEntryKind::EditRevision) {
								if (const auto live = data.message(tdPeer, ::MsgId(int64(row.msgId)))) {
									row.currentText = live->originalText().text;
								}
							}
						}
					}
					state->allRows = std::move(fetched);
					state->loading = false;
					(*renderList)();
				});
			});
		};

		if (initialPeerId != 0) {
			const auto scopeToggle = ::Settings::AddButtonWithIcon(
				layout,
				rpl::single(Spark::Tr(
					"Filter: Only %1 (toggle for All Chats)",
					"Фильтр: только %1 (нажмите для всех чатов)",
					"Filter: Nur %1 (für alle Chats umschalten)").arg(initialPeerName)),
				st::settingsButtonNoIcon);
			scopeToggle->toggleOn(rpl::single(true));
			scopeToggle->toggledChanges() | rpl::on_next([state, initialPeerId, reloadVault](bool onlyThis) {
				state->peerFilter = onlyThis ? initialPeerId : PeerId(0);
				(*reloadVault)();
			}, scopeToggle->lifetime());
		}

		filterTabs->sectionActivated() | rpl::on_next([state, renderList](int sec) {
			state->typeFilter = sec;
			(*renderList)();
		}, filterTabs->lifetime());

		searchInput->changes() | rpl::on_next([state, searchInput, renderList] {
			state->searchQuery = searchInput->getLastText();
			(*renderList)();
		}, searchInput->lifetime());

		box->addLeftButton(
			Spark::TrValue("Refresh", "Обновить", "Aktualisieren"),
			[reloadVault] { (*reloadVault)(); });
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });

		(*reloadVault)();
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #2 Multi-Chat Quote Cart
// ---------------------------------------------------------------------------
void AddMessageToQuoteCart(
		Window::SessionController *controller,
		HistoryItem *item) {
	if (!controller || !item || SparkSettings::streamerMode()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(controller->session().userId().bare);
	const auto peer = item->history()->peer;
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto msgId = static_cast<MsgId>(item->id.bare);
	QString text = item->originalText().text.trimmed();
	if (text.isEmpty() && item->media()) {
		text = Spark::Tr("[Media]", "[Медиа]", "[Medien]");
	}
	int count = 0;
	{
		auto &store = CartStore();
		std::lock_guard<std::mutex> lock(store.mutex);
		const auto dup = std::find_if(store.items.begin(), store.items.end(), [&](const QuoteCartItem &it) {
			return it.accountId == accountId && it.peerId == peerId && it.msgId == msgId;
		});
		if (dup == store.items.end()) {
			store.items.push_back(QuoteCartItem{
				.accountId = accountId,
				.peerId = peerId,
				.msgId = msgId,
				.peerTitle = peer->name(),
				.senderName = item->from() ? item->from()->name() : peer->name(),
				.text = text.left(1200),
				.date = item->date(),
			});
		}
		for (const auto &it : store.items) {
			if (it.accountId == accountId) ++count;
		}
	}
	CartStore().countChanged.fire_copy(count);
	controller->showToast(Spark::Tr(
		"Added to Quote Cart (%1 items). Open via Ctrl+K -> Quote Cart.",
		"Добавлено в корзину цитат (%1 шт.). Откройте через Ctrl+K -> Корзина цитат.",
		"Zum Zitat-Warenkorb hinzugefügt (%1). Öffnen über Ctrl+K -> Zitat-Warenkorb.").arg(count));
}

int QuoteCartCount(AccountId accountId) {
	auto &store = CartStore();
	std::lock_guard<std::mutex> lock(store.mutex);
	int n = 0;
	for (const auto &it : store.items) {
		if (it.accountId == accountId) ++n;
	}
	return n;
}

rpl::producer<int> QuoteCartCountChanged() {
	return CartStore().countChanged.events();
}

void ShowQuoteCartBox(Window::SessionController *controller) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);
	const auto accountId = static_cast<AccountId>(controller->session().userId().bare);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct CartUiState {
			int formatMode = 0;
		};
		const auto uiState = box->lifetime().make_state<CartUiState>();

		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Multi-Chat Quote Cart",
			"Корзина цитат (из разных чатов)",
			"Multi-Chat Zitat-Warenkorb"));

		const auto layout = box->verticalLayout();

		const auto fmtTabs = box->addRow(
			object_ptr<::Ui::SettingsSlider>(box, st::settingsSlider),
			st::settingsBigScalePadding);
		fmtTabs->addSection(Spark::Tr("Digest", "Дайджест", "Digest"));
		fmtTabs->addSection(Spark::Tr("Quoted", "Цитаты", "Zitiert"));
		fmtTabs->addSection(Spark::Tr("List", "Список", "Liste"));
		fmtTabs->setActiveSectionFast(0);

		const auto listWrap = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

		const auto snapshotItems = [accountId]() {
			std::vector<QuoteCartItem> out;
			auto &store = CartStore();
			std::lock_guard<std::mutex> lock(store.mutex);
			for (const auto &it : store.items) {
				if (it.accountId == accountId) {
					out.push_back(it);
				}
			}
			return out;
		};

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [boxWeak = base::make_weak(box.get()), weakCtrl, accountId, listWrap, snapshotItems, rebuild] {
			const auto strongBox = boxWeak.get();
			if (!strongBox) {
				return;
			}
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto items = snapshotItems();
			if (items.empty()) {
				listWrap->add(
					object_ptr<::Ui::FlatLabel>(
						listWrap,
						Spark::TrValue(
							"Quote Cart is empty. Right-click any message in any chat -> Spark Tools -> Add to Quote Cart.",
							"Корзина цитат пуста. Нажмите ПКМ по любому сообщению -> Spark Tools -> В корзину цитат.",
							"Der Zitat-Warenkorb ist leer. Rechtsklick auf eine Nachricht -> Spark Tools -> In Zitat-Warenkorb."),
						st::boxDividerLabel),
					st::boxRowPadding);
			} else {
				for (std::size_t i = 0; i < items.size(); ++i) {
					const auto &it = items[i];
					listWrap->add(
						object_ptr<::Ui::FlatLabel>(
							listWrap,
							rpl::single(QStringLiteral("%1. [%2] %3 · %4")
								.arg(i + 1)
								.arg(it.peerTitle, it.senderName, FormatVaultTime(it.date))),
							st::settingsExperimentalTitle),
						st::boxRowPadding);
					const auto lbl = listWrap->add(
						object_ptr<::Ui::FlatLabel>(
							listWrap,
							rpl::single(it.text.left(280)),
							st::boxLabel),
						st::boxRowPadding);
					lbl->setSelectable(true);

					const auto rmBtn = ::Settings::AddButtonWithIcon(
						listWrap,
						Spark::TrValue("Remove Quote", "Убрать цитату", "Zitat entfernen"),
						st::settingsButtonLight,
						{ &st::menuIconDelete });
					const auto pid = it.peerId;
					const auto mid = it.msgId;
					rmBtn->setClickedCallback([accountId, pid, mid, rebuild] {
						int left = 0;
						{
							auto &store = CartStore();
							std::lock_guard<std::mutex> lock(store.mutex);
							store.items.erase(
								std::remove_if(store.items.begin(), store.items.end(), [&](const QuoteCartItem &q) {
									return q.accountId == accountId && q.peerId == pid && q.msgId == mid;
								}),
								store.items.end());
							for (const auto &q : store.items) {
								if (q.accountId == accountId) ++left;
							}
						}
						CartStore().countChanged.fire_copy(left);
						(*rebuild)();
					});
					::Ui::AddDivider(listWrap);
				}
			}
			if (strongBox->width() > 0) {
				listWrap->resizeToWidth(strongBox->width());
			}
		};

		fmtTabs->sectionActivated() | rpl::on_next([uiState](int sec) {
			uiState->formatMode = sec;
		}, fmtTabs->lifetime());

		box->addLeftButton(
			Spark::TrValue("Clear", "Очистить", "Leeren"),
			[accountId, rebuild] {
				{
					auto &store = CartStore();
					std::lock_guard<std::mutex> lock(store.mutex);
					store.items.erase(
						std::remove_if(store.items.begin(), store.items.end(), [&](const QuoteCartItem &q) {
							return q.accountId == accountId;
						}),
						store.items.end());
				}
				CartStore().countChanged.fire_copy(0);
				(*rebuild)();
			});

		box->addButton(
			Spark::TrValue("Copy Summary", "Копировать", "Kopieren"),
			[box, uiState, snapshotItems] {
				const auto items = snapshotItems();
				if (items.empty()) {
					return;
				}
				QGuiApplication::clipboard()->setText(FormatCartSummary(items, uiState->formatMode));
				box->showToast(Spark::Tr(
					"Quote Cart summary copied!",
					"Сводка цитат скопирована!",
					"Zitat-Zusammenfassung kopiert!"));
			});

		box->addButton(
			Spark::TrValue("Send to Active Chat", "В активный чат", "An Chat senden"),
			[box, weakCtrl, uiState, snapshotItems] {
				const auto items = snapshotItems();
				const auto ctrl = weakCtrl.get();
				if (items.empty() || !ctrl) {
					return;
				}
				PeerData *peer = ctrl->activeChatCurrent().peer();
				if (!peer) {
					peer = ctrl->session().user();
				}
				if (!peer || !Data::CanSendTexts(peer)) {
					box->showToast(Spark::Tr(
						"Cannot send to active chat.",
						"Нельзя отправить в активный чат.",
						"Senden an aktiven Chat nicht möglich."));
					return;
				}
				auto msg = Api::MessageToSend(
					Api::SendAction(ctrl->session().data().history(peer)));
				msg.action.clearDraft = false;
				msg.textWithTags = { FormatCartSummary(items, uiState->formatMode), {} };
				ctrl->session().api().sendMessage(std::move(msg));
				ctrl->showToast(Spark::Tr(
					"Sent %1 quotes to %2!",
					"Отправлено %1 цитат в %2!",
					"%1 Zitate an %2 gesendet!").arg(items.size()).arg(peer->name()));
				box->closeBox();
			});

		(*rebuild)();
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #3 Floating Always-on-Top Scratchpad
// ---------------------------------------------------------------------------
void ToggleFloatingScratchpad(Window::SessionController *controller) {
	if (SparkSettings::streamerMode()) {
		if (gScratchpad) {
			gScratchpad->hide();
		}
		return;
	}
	if (!gScratchpad) {
		gScratchpad = new FloatingScratchpadWidget(controller);
		if (const auto screen = QGuiApplication::screenAt(QCursor::pos())) {
			const auto geom = screen->availableGeometry();
			gScratchpad->move(
				geom.right() - gScratchpad->width() - 32,
				geom.bottom() - gScratchpad->height() - 48);
		}
	} else {
		gScratchpad->setController(controller);
	}
	if (gScratchpad->isVisible()) {
		gScratchpad->hide();
	} else {
		gScratchpad->show();
		gScratchpad->raise();
		gScratchpad->activateWindow();
		gScratchpad->focusEditor();
	}
}

// ---------------------------------------------------------------------------
// #6 Screen Region OCR & Translator
// ---------------------------------------------------------------------------
void StartScreenRegionOcr(Window::SessionController *controller) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	auto *screen = QGuiApplication::screenAt(QCursor::pos());
	if (!screen) {
		screen = QGuiApplication::primaryScreen();
	}
	if (!screen) {
		return;
	}
	const QPixmap capture = screen->grabWindow(0);
	if (capture.isNull()) {
		if (controller) {
			controller->showToast(Spark::Tr(
				"Could not capture desktop screen.",
				"Не удалось захватить экран.",
				"Bildschirmaufnahme fehlgeschlagen."));
		}
		return;
	}
	auto *overlay = new ScreenRegionOcrOverlay(
		controller,
		capture,
		screen->geometry());
	overlay->showFullScreen();
	overlay->raise();
	overlay->activateWindow();
}

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
