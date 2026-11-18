// Spark Desktop - Batch 3 Native UI: Radar, Drip Queue, Audio Mini-Player,
// Voice/Round-Video File Injection, 2/3-Pane Window Tiling & Material Settings.
#include "spark/ui/spark_batch3_ui.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/features/spark_media_radar.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_chat_participant_status.h"
#include "data/data_document.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "main/main_session.h"
#include "media/audio/media_audio.h"
#include "media/player/media_player_instance.h"
#include "settings/settings_common.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/platform/ui_platform_utility.h"
#include "ui/rp_widget.h"
#include "ui/text/format_song_document_name.h"
#include "ui/text/format_values.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_separate_id.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QGuiApplication>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QScreen>
#include <QtGui/QWindow>

#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace Spark::Ui {
namespace {

constexpr auto kMaxDripChunks = 50;
constexpr auto kMinDripIntervalSec = 2;
constexpr auto kMaxDripIntervalSec = 30;
constexpr qint64 kMaxVoiceOrRoundFileBytes = 64LL * 1024LL * 1024LL;

enum class DripSplitMode {
	Lines = 0,
	Paragraphs = 1,
};

struct DripQueueState {
	base::weak_ptr<Main::Session> session;
	PeerId peerId = 0;
	std::deque<QString> chunks;
	int intervalSec = 3;
	base::Timer timer;
};

[[nodiscard]] std::map<AccountId, std::unique_ptr<DripQueueState>> &DripQueues() {
	static auto queues = std::map<AccountId, std::unique_ptr<DripQueueState>>();
	return queues;
}

[[nodiscard]] AccountId AccountIdForController(
		not_null<Window::SessionController*> controller) {
	return static_cast<AccountId>(controller->session().userId().bare);
}

[[nodiscard]] ::PeerId ToTdPeerId(PeerId id) {
	return ::PeerId(static_cast<uint64>(id));
}

[[nodiscard]] QString FormatLocalTimestamp(std::int64_t seconds) {
	if (seconds <= 0) {
		return Spark::Tr("Unknown time", "Неизвестное время", "Unbekannte Zeit");
	}
	const auto dt = QDateTime::fromSecsSinceEpoch(seconds).toLocalTime();
	return QLocale().toString(dt, QLocale::ShortFormat);
}

[[nodiscard]] std::deque<QString> SplitDripChunks(
		const QString &rawText,
		DripSplitMode mode,
		bool *truncatedOut = nullptr) {
	if (truncatedOut) {
		*truncatedOut = false;
	}
	auto normalized = rawText;
	normalized.replace(u"\r\n"_q, u"\n"_q);
	normalized.replace(u'\r', u'\n');

	QStringList parts;
	if (mode == DripSplitMode::Lines) {
		parts = normalized.split(u'\n', Qt::SkipEmptyParts);
	} else {
		static const QRegularExpression kBlankLineSep(u"\\n\\s*\\n+"_q);
		parts = normalized.split(kBlankLineSep, Qt::SkipEmptyParts);
	}

	std::deque<QString> result;
	for (const auto &part : parts) {
		const auto trimmed = part.trimmed();
		if (trimmed.isEmpty()) {
			continue;
		}
		if (int(result.size()) >= kMaxDripChunks) {
			if (truncatedOut) {
				*truncatedOut = true;
			}
			break;
		}
		result.push_back(trimmed);
	}
	return result;
}

void ProcessDripTick(AccountId accountId) {
	auto &queues = DripQueues();
	const auto it = queues.find(accountId);
	if (it == queues.end()) {
		return;
	}

	auto &state = *it->second;
	const auto session = state.session.get();
	if (!session || SparkSettings::streamerMode() || state.chunks.empty()) {
		state.timer.cancel();
		queues.erase(it);
		return;
	}

	const auto peer = session->data().peerLoaded(ToTdPeerId(state.peerId));
	if (!peer || !::Data::CanSendAnything(peer)) {
		state.timer.cancel();
		queues.erase(it);
		return;
	}

	const auto text = std::move(state.chunks.front());
	state.chunks.pop_front();

	const auto history = session->data().history(peer);
	auto action = Api::SendAction(history);
	action.clearDraft = false;
	auto msg = Api::MessageToSend(action);
	msg.textWithTags = TextWithTags{ text };
	session->api().sendMessage(std::move(msg));

	if (state.chunks.empty()) {
		state.timer.cancel();
		queues.erase(it);
		return;
	}

	const auto delayMs = crl::time(
		std::clamp(state.intervalSec, kMinDripIntervalSec, kMaxDripIntervalSec))
		* 1000;
	state.timer.callOnce(delayMs);
}

class AudioMiniPlayerWidget final : public ::Ui::RpWidget {
public:
	AudioMiniPlayerWidget();

	void ensureVisibleAndPositioned();

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	enum class HitTarget {
		None,
		Close,
		SeekBar,
		Prev,
		PlayPause,
		Next,
	};

	[[nodiscard]] QRect closeRect() const;
	[[nodiscard]] QRect seekHitRect() const;
	[[nodiscard]] QRect seekBarRect() const;
	[[nodiscard]] QRect prevRect() const;
	[[nodiscard]] QRect playPauseRect() const;
	[[nodiscard]] QRect nextRect() const;
	[[nodiscard]] HitTarget hitTest(QPoint pos) const;

	void refreshActiveType();
	void refreshFromPlayer();
	void handleTrackState(const ::Media::Player::TrackState &state);
	[[nodiscard]] float64 progressFromPos(QPoint pos) const;

	AudioMsgId::Type _type = AudioMsgId::Type::Song;
	bool _voiceIsActive = false;
	bool _hasTrack = false;
	bool _playing = false;
	bool _prevAvailable = false;
	bool _nextAvailable = false;
	bool _canSeek = false;
	QString _title;
	QString _subtitle;
	QString _timeText;
	float64 _progress = 0.0;

	bool _positioned = false;
	bool _dragging = false;
	bool _seeking = false;
	float64 _seekProgress = 0.0;
	QPoint _dragOffset;
	HitTarget _hover = HitTarget::None;
	HitTarget _pressed = HitTarget::None;
};

AudioMiniPlayerWidget::AudioMiniPlayerWidget()
: ::Ui::RpWidget(nullptr) {
	setWindowFlags(Qt::Tool
		| Qt::WindowStaysOnTopHint
		| Qt::FramelessWindowHint
		| Qt::NoDropShadowWindowHint);
	setAttribute(Qt::WA_TranslucentBackground);
	setAttribute(Qt::WA_NoSystemBackground);
	setAttribute(Qt::WA_MacAlwaysShowToolWindow);
	setAttribute(Qt::WA_ShowWithoutActivating);
	setAttribute(Qt::WA_DeleteOnClose, false);
	setMouseTracking(true);
	setFixedSize(340, 96);

	::Ui::Platform::InitOnTopPanel(this);

	rpl::merge(
		shownValue() | rpl::to_empty,
		paintRequest() | rpl::to_empty
	) | rpl::map([=] {
		return windowHandle() && windowHandle()->isExposed();
	}) | rpl::distinct_until_changed(
	) | rpl::filter([](bool exposed) {
		return exposed;
	}) | rpl::on_next([=] {
		::Ui::Platform::ClearTransientParent(this);
		::Ui::Platform::InitOnTopPanel(this);
	}, lifetime());

	const auto player = ::Media::Player::instance();
	player->trackChanged(
	) | rpl::on_next([=](AudioMsgId::Type) {
		refreshActiveType();
		refreshFromPlayer();
	}, lifetime());

	rpl::merge(
		player->tracksFinished() | rpl::to_empty,
		player->stops(AudioMsgId::Type::Voice),
		player->stops(AudioMsgId::Type::Song)
	) | rpl::on_next([=] {
		refreshActiveType();
		refreshFromPlayer();
	}, lifetime());

	player->updatedNotifier(
	) | rpl::on_next([=](const ::Media::Player::TrackState &state) {
		handleTrackState(state);
	}, lifetime());

	SparkSettings::changes(
	) | rpl::filter([](const QString &key) {
		return key == u"streamerMode"_q;
	}) | rpl::on_next([=] {
		if (SparkSettings::streamerMode()) {
			hide();
			close();
		}
	}, lifetime());

	Spark::UiLangChanged(
	) | rpl::on_next([=] {
		refreshFromPlayer();
	}, lifetime());

	refreshActiveType();
	refreshFromPlayer();
}

void AudioMiniPlayerWidget::ensureVisibleAndPositioned() {
	if (!_positioned) {
		if (const auto screen = QGuiApplication::primaryScreen()) {
			const auto avail = screen->availableGeometry();
			const auto x = avail.x() + avail.width() - width() - 20;
			const auto y = avail.y() + avail.height() - height() - 20;
			move(x, y);
		}
		_positioned = true;
	}
	refreshActiveType();
	refreshFromPlayer();
	show();
	raise();
}

QRect AudioMiniPlayerWidget::closeRect() const {
	return QRect(306, 10, 22, 22);
}

QRect AudioMiniPlayerWidget::seekHitRect() const {
	return QRect(14, 50, 312, 14);
}

QRect AudioMiniPlayerWidget::seekBarRect() const {
	return QRect(14, 55, 312, 4);
}

QRect AudioMiniPlayerWidget::prevRect() const {
	return QRect(114, 65, 28, 24);
}

QRect AudioMiniPlayerWidget::playPauseRect() const {
	return QRect(154, 63, 32, 26);
}

QRect AudioMiniPlayerWidget::nextRect() const {
	return QRect(198, 65, 28, 24);
}

AudioMiniPlayerWidget::HitTarget AudioMiniPlayerWidget::hitTest(
		QPoint pos) const {
	if (closeRect().contains(pos)) {
		return HitTarget::Close;
	}
	if (seekHitRect().contains(pos)) {
		return HitTarget::SeekBar;
	}
	if (prevRect().contains(pos)) {
		return HitTarget::Prev;
	}
	if (playPauseRect().contains(pos)) {
		return HitTarget::PlayPause;
	}
	if (nextRect().contains(pos)) {
		return HitTarget::Next;
	}
	return HitTarget::None;
}

float64 AudioMiniPlayerWidget::progressFromPos(QPoint pos) const {
	const auto bar = seekBarRect();
	if (bar.width() <= 0) {
		return 0.0;
	}
	return std::clamp(
		float64(pos.x() - bar.left()) / float64(bar.width()),
		0.0,
		1.0);
}

void AudioMiniPlayerWidget::refreshActiveType() {
	const auto player = ::Media::Player::instance();
	auto hasActive = [&](AudioMsgId::Type type) {
		const auto current = player->current(type);
		const auto state = player->getState(type);
		return current.audio()
			&& (current == state.id)
			&& !::Media::Player::IsStoppedOrStopping(state.state);
	};
	if (hasActive(AudioMsgId::Type::Voice)) {
		_voiceIsActive = true;
		_type = AudioMsgId::Type::Voice;
	} else if (hasActive(AudioMsgId::Type::Song)) {
		_voiceIsActive = false;
		_type = AudioMsgId::Type::Song;
	} else {
		_voiceIsActive = false;
		if (player->current(AudioMsgId::Type::Song).audio()) {
			_type = AudioMsgId::Type::Song;
		} else if (player->current(AudioMsgId::Type::Voice).audio()) {
			_type = AudioMsgId::Type::Voice;
		} else {
			_type = AudioMsgId::Type::Song;
		}
	}
}

void AudioMiniPlayerWidget::refreshFromPlayer() {
	handleTrackState(::Media::Player::instance()->getState(_type));
}

void AudioMiniPlayerWidget::handleTrackState(
		const ::Media::Player::TrackState &state) {
	refreshActiveType();
	const auto player = ::Media::Player::instance();
	const auto current = player->current(_type);
	const auto doc = current.audio();
	const auto activeState = (state.id.type() == _type)
		? state
		: player->getState(_type);

	if (!doc) {
		_hasTrack = false;
		_playing = false;
		_prevAvailable = false;
		_nextAvailable = false;
		_canSeek = false;
		_title = Spark::Tr(
			"No active audio playing — start any voice/music track",
			"Нет активного аудио — запустите голосовое или музыку",
			"Keine aktive Audiowiedergabe – starte eine Sprachnachricht oder Musik");
		_subtitle = QString();
		_timeText = u"0:00 / 0:00"_q;
		_progress = 0.0;
		update();
		return;
	}

	_hasTrack = true;
	if (doc->isVoiceMessage() || doc->isVideoMessage()) {
		const auto composed = ::Ui::Text::FormatVoiceName(
			doc,
			current.contextId()).composedName();
		_title = composed.title.isEmpty()
			? Spark::Tr("Voice Message", "Голосовое сообщение", "Sprachnachricht")
			: composed.title;
		_subtitle = composed.performer.isEmpty()
			? (doc->isVideoMessage()
				? Spark::Tr("Video Note", "Видеосообщение", "Videonachricht")
				: Spark::Tr("Voice Message", "Голосовое сообщение", "Sprachnachricht"))
			: composed.performer;
	} else {
		const auto composed = ::Ui::Text::FormatSongNameFor(doc).composedName();
		_title = composed.title.isEmpty()
			? (doc->filename().isEmpty()
				? Spark::Tr("Audio Track", "Аудиотрек", "Audiotrack")
				: doc->filename())
			: composed.title;
		_subtitle = composed.performer;
	}

	const auto freq = (activeState.frequency > 0)
		? activeState.frequency
		: ::Media::Player::kDefaultFrequency;
	const auto totalSamples = activeState.length
		? activeState.length
		: (doc->duration() > 0 ? (doc->duration() * freq) / 1000 : 0);
	const auto totalSec = totalSamples / freq;
	const auto posSamples = (!::Media::Player::IsStoppedOrStopping(activeState.state))
		? activeState.position
		: 0;
	const auto posSec = posSamples / freq;

	_timeText = u"%1 / %2"_q.arg(
		::Ui::FormatDurationText(posSec),
		::Ui::FormatDurationText(totalSec));

	if (!_seeking) {
		_progress = (activeState.length > 0
			&& !::Media::Player::IsStoppedOrStopping(activeState.state))
			? std::clamp(
				float64(activeState.position) / float64(activeState.length),
				0.0,
				1.0)
			: 0.0;
	}

	_playing = ::Media::Player::ShowPauseIcon(activeState.state)
		|| player->isSeeking(_type);
	_prevAvailable = player->previousAvailable(_type);
	_nextAvailable = player->nextAvailable(_type);
	_canSeek = !doc->isVideoMessage() && (activeState.length > 0);
	update();
}

void AudioMiniPlayerWidget::paintEvent(QPaintEvent *e) {
	Q_UNUSED(e);
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const auto card = QRectF(2, 2, width() - 4, height() - 4);
	p.setBrush(st::windowBg->c);
	auto borderColor = st::windowSubTextFg->c;
	borderColor.setAlpha(60);
	p.setPen(QPen(borderColor, 1.0));
	p.drawRoundedRect(card, 12.0, 12.0);

	// Title
	auto titleFont = font();
	titleFont.setPointSizeF(9.5);
	titleFont.setWeight(QFont::DemiBold);
	p.setFont(titleFont);
	p.setPen(st::windowFg->c);
	const auto titleMetrics = QFontMetrics(titleFont);
	const auto elidedTitle = titleMetrics.elidedText(
		_title,
		Qt::ElideRight,
		284);
	p.drawText(QRect(14, 11, 284, 18), Qt::AlignLeft | Qt::AlignVCenter, elidedTitle);

	// Subtitle + Time
	auto subFont = font();
	subFont.setPointSizeF(8.5);
	p.setFont(subFont);
	p.setPen(st::windowSubTextFg->c);
	const auto metaLine = _subtitle.isEmpty()
		? _timeText
		: u"%1 · %2"_q.arg(_subtitle, _timeText);
	const auto elidedMeta = QFontMetrics(subFont).elidedText(
		metaLine,
		Qt::ElideRight,
		284);
	p.drawText(QRect(14, 30, 284, 16), Qt::AlignLeft | Qt::AlignVCenter, elidedMeta);

	// Close (×) button
	const auto cr = closeRect();
	if (_hover == HitTarget::Close) {
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(cr, 6.0, 6.0);
	}
	p.setPen(QPen(st::windowSubTextFg->c, 1.6, Qt::SolidLine, Qt::RoundCap));
	p.drawLine(cr.left() + 6, cr.top() + 6, cr.right() - 6, cr.bottom() - 6);
	p.drawLine(cr.right() - 6, cr.top() + 6, cr.left() + 6, cr.bottom() - 6);

	// Progress bar
	const auto bar = seekBarRect();
	auto trackColor = st::windowSubTextFg->c;
	trackColor.setAlpha(55);
	p.setPen(Qt::NoPen);
	p.setBrush(trackColor);
	p.drawRoundedRect(bar, 2.0, 2.0);

	const auto displayProgress = _seeking ? _seekProgress : _progress;
	const auto fillW = std::clamp(
		displayProgress * bar.width(),
		0.0,
		double(bar.width()));
	if (fillW > 0.5) {
		p.setBrush(st::windowActiveTextFg->c);
		p.drawRoundedRect(
			QRectF(bar.left(), bar.top(), fillW, bar.height()),
			2.0,
			2.0);
	}
	if (_canSeek && (_hover == HitTarget::SeekBar || _seeking)) {
		const auto knobX = bar.left() + fillW;
		const auto knobY = bar.center().y() + 0.5;
		p.setBrush(st::windowActiveTextFg->c);
		p.drawEllipse(QPointF(knobX, knobY), 4.5, 4.5);
	}

	// Prev button
	const auto pr = prevRect();
	if (_hover == HitTarget::Prev && _prevAvailable) {
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(pr, 6.0, 6.0);
	}
	auto prevColor = _prevAvailable ? st::windowFg->c : st::windowSubTextFg->c;
	if (!_prevAvailable) {
		prevColor.setAlpha(110);
	}
	p.setPen(Qt::NoPen);
	p.setBrush(prevColor);
	const auto pc = pr.center();
	p.drawRect(pc.x() - 6, pc.y() - 5, 2, 10);
	QPainterPath prevTri;
	prevTri.moveTo(pc.x() - 3, pc.y());
	prevTri.lineTo(pc.x() + 5, pc.y() - 5);
	prevTri.lineTo(pc.x() + 5, pc.y() + 5);
	prevTri.closeSubpath();
	p.drawPath(prevTri);

	// Play / Pause pill button
	const auto pp = playPauseRect();
	auto pillColor = _hasTrack
		? st::windowActiveTextFg->c
		: st::windowSubTextFg->c;
	if (!_hasTrack) {
		pillColor.setAlpha(100);
	} else if (_hover == HitTarget::PlayPause) {
		pillColor = pillColor.lighter(112);
	}
	p.setPen(Qt::NoPen);
	p.setBrush(pillColor);
	p.drawRoundedRect(pp, 13.0, 13.0);

	p.setBrush(st::windowBg->c);
	const auto ppc = pp.center();
	if (_playing) {
		p.drawRoundedRect(ppc.x() - 4, ppc.y() - 5, 3, 10, 1.0, 1.0);
		p.drawRoundedRect(ppc.x() + 2, ppc.y() - 5, 3, 10, 1.0, 1.0);
	} else {
		QPainterPath playTri;
		playTri.moveTo(ppc.x() - 3, ppc.y() - 5);
		playTri.lineTo(ppc.x() + 6, ppc.y());
		playTri.lineTo(ppc.x() - 3, ppc.y() + 5);
		playTri.closeSubpath();
		p.drawPath(playTri);
	}

	// Next button
	const auto nr = nextRect();
	if (_hover == HitTarget::Next && _nextAvailable) {
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(nr, 6.0, 6.0);
	}
	auto nextColor = _nextAvailable ? st::windowFg->c : st::windowSubTextFg->c;
	if (!_nextAvailable) {
		nextColor.setAlpha(110);
	}
	p.setPen(Qt::NoPen);
	p.setBrush(nextColor);
	const auto nc = nr.center();
	p.drawRect(nc.x() + 4, nc.y() - 5, 2, 10);
	QPainterPath nextTri;
	nextTri.moveTo(nc.x() + 3, nc.y());
	nextTri.lineTo(nc.x() - 5, nc.y() - 5);
	nextTri.lineTo(nc.x() - 5, nc.y() + 5);
	nextTri.closeSubpath();
	p.drawPath(nextTri);
}

void AudioMiniPlayerWidget::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	const auto pos = e->pos();
	const auto target = hitTest(pos);
	_pressed = target;

	if (target == HitTarget::SeekBar && _canSeek) {
		_seeking = true;
		_seekProgress = progressFromPos(pos);
		::Media::Player::instance()->startSeeking(_type);
		update();
		return;
	}

	if (target == HitTarget::None) {
		_dragging = true;
		_dragOffset = e->globalPosition().toPoint() - frameGeometry().topLeft();
	}
}

void AudioMiniPlayerWidget::mouseMoveEvent(QMouseEvent *e) {
	if (_seeking) {
		_seekProgress = progressFromPos(e->pos());
		update();
		return;
	}
	if (_dragging) {
		move(e->globalPosition().toPoint() - _dragOffset);
		return;
	}
	const auto nextHover = hitTest(e->pos());
	if (_hover != nextHover) {
		_hover = nextHover;
		setCursor((_hover == HitTarget::None)
			? style::cur_default
			: style::cur_pointer);
		update();
	}
}

void AudioMiniPlayerWidget::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	if (_seeking) {
		const auto finalProgress = progressFromPos(e->pos());
		_seeking = false;
		_progress = finalProgress;
		::Media::Player::instance()->finishSeeking(_type, finalProgress);
		_pressed = HitTarget::None;
		update();
		return;
	}
	if (_dragging) {
		_dragging = false;
		_pressed = HitTarget::None;
		return;
	}

	const auto releasedOn = hitTest(e->pos());
	const auto clicked = base::take(_pressed);
	if (releasedOn != clicked) {
		return;
	}

	const auto player = ::Media::Player::instance();
	switch (clicked) {
	case HitTarget::Close:
		hide();
		break;
	case HitTarget::Prev:
		if (_prevAvailable) {
			player->previous(_type);
		}
		break;
	case HitTarget::PlayPause:
		if (_hasTrack) {
			player->playPauseCancelClicked(_type);
		}
		break;
	case HitTarget::Next:
		if (_nextAvailable) {
			player->next(_type);
		}
		break;
	default:
		break;
	}
}

void AudioMiniPlayerWidget::leaveEventHook(QEvent *e) {
	Q_UNUSED(e);
	if (_hover != HitTarget::None) {
		_hover = HitTarget::None;
		setCursor(style::cur_default);
		update();
	}
}

QPointer<AudioMiniPlayerWidget> gMiniPlayer;

} // namespace

void ShowRadarFeedBox(not_null<Window::SessionController*> controller) {
	MediaRadar::ensureLoaded();
	const auto accountId = AccountIdForController(controller);
	const auto weakController = base::make_weak(controller.get());

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Mention & Keyword Radar",
			"Радар упоминаний и ключевых слов",
			"Erwähnungs- & Keyword-Radar"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Radar Settings",
				"Настройки радара",
				"Radar-Einstellungen"));

		const auto enabledToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Enable Mention & Keyword Radar",
				"Включить радар упоминаний и ключевых слов",
				"Erwähnungs- & Keyword-Radar aktivieren"),
			st::settingsButtonNoIcon);
		enabledToggle->toggleOn(rpl::single(MediaRadar::radarEnabled()));
		enabledToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			MediaRadar::setRadarEnabled(enabled);
		}, enabledToggle->lifetime());

		const auto mentionsToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Track @Mentions & Replies",
				"Отслеживать @упоминания и ответы",
				"@Erwähnungen & Antworten verfolgen"),
			st::settingsButtonNoIcon);
		mentionsToggle->toggleOn(
			rpl::single(MediaRadar::radarTrackMentions()));
		mentionsToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			MediaRadar::setRadarTrackMentions(enabled);
		}, mentionsToggle->lifetime());

		const auto toastToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Show Radar Toast Alerts",
				"Показывать всплывающие уведомления радара",
				"Radar-Toast-Benachrichtigungen anzeigen"),
			st::settingsButtonNoIcon);
		toastToggle->toggleOn(rpl::single(MediaRadar::radarToastEnabled()));
		toastToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			MediaRadar::setRadarToastEnabled(enabled);
		}, toastToggle->lifetime());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Rule Builder",
				"Конструктор правил",
				"Regel-Editor"));

		const auto patternField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Keyword or QRegularExpression pattern...",
					"Ключевое слово или шаблон QRegularExpression...",
					"Schlüsselwort oder QRegularExpression-Muster...")),
			st::boxRowPadding);

		const auto regexCheckbox = box->addRow(
			object_ptr<::Ui::Checkbox>(
				box,
				Spark::Tr("Regex", "Регулярное выражение", "Regex"),
				false,
				st::defaultCheckbox),
			st::boxRowPadding);

		const auto rulesLayout = std::make_shared<::Ui::VerticalLayout*>(
			nullptr);
		const auto feedLayout = std::make_shared<::Ui::VerticalLayout*>(
			nullptr);
		const auto rebuildRules = std::make_shared<Fn<void()>>();
		const auto rebuildFeed = std::make_shared<Fn<void()>>();

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Add Keyword / Rule",
				"Добавить слово / правило",
				"Schlüsselwort / Regel hinzufügen"),
			st::settingsButtonLight,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			const auto pattern = patternField->getLastText().trimmed();
			if (pattern.isEmpty()) {
				patternField->showError();
				box->showToast(Spark::Tr(
					"Enter a keyword or regex pattern.",
					"Введите ключевое слово или шаблон regex.",
					"Gib ein Schlüsselwort oder Regex-Muster ein."));
				return;
			}
			QString err;
			if (!MediaRadar::addRadarRule(
					pattern,
					regexCheckbox->checked(),
					&err)) {
				patternField->showError();
				box->showToast(err.isEmpty()
					? Spark::Tr(
						"Invalid radar rule.",
						"Некорректное правило радара.",
						"Ungültige Radar-Regel.")
					: err);
				return;
			}
			patternField->clear();
			box->showToast(Spark::Tr(
				"Radar rule added.",
				"Правило радара добавлено.",
				"Radar-Regel hinzugefügt."));
			if (*rebuildRules) {
				(*rebuildRules)();
			}
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Configured Rules",
				"Настроенные правила",
				"Konfigurierte Regeln"));
		*rulesLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Unified Radar Feed",
				"Общая лента радара",
				"Einheitlicher Radar-Feed"));

		const auto searchField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Search radar hits...",
					"Поиск по срабатываниям радара...",
					"Radar-Treffer durchsuchen...")),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			searchField->setFocusFast();
		});

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue("Clear Feed", "Очистить ленту", "Feed leeren"),
			st::settingsButton,
			{ &st::menuIconDelete }
		)->setClickedCallback([=] {
			MediaRadar::clearRadarHits(accountId);
			box->showToast(Spark::Tr(
				"Radar feed cleared.",
				"Лента радара очищена.",
				"Radar-Feed geleert."));
			if (*rebuildFeed) {
				(*rebuildFeed)();
			}
		});

		*feedLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		*rebuildRules = [=] {
			const auto rl = *rulesLayout;
			if (!rl) {
				return;
			}
			rl->clear();
			const auto rules = MediaRadar::radarRules();
			if (rules.empty()) {
				rl->add(
					object_ptr<::Ui::FlatLabel>(
						rl,
						Spark::Tr(
							"No radar keyword or regex rules configured.",
							"Правила ключевых слов или regex ещё не настроены.",
							"Keine Radar-Schlüsselwort- oder Regex-Regeln konfiguriert."),
						st::boxLabel),
					st::boxRowPadding);
			} else {
				for (const auto &rule : rules) {
					const auto title = u"%1 %2"_q.arg(
						rule.isRegex
							? Spark::Tr("[Regex]", "[Regex]", "[Regex]")
							: Spark::Tr("[Keyword]", "[Ключ. слово]", "[Schlüsselwort]"),
						rule.pattern);
					const auto row = ::Settings::AddButtonWithLabel(
						rl,
						rpl::single(title),
						rule.enabled
							? Spark::TrValue("Active", "Активно", "Aktiv")
							: Spark::TrValue("Paused", "На паузе", "Pausiert"),
						st::settingsButtonNoIcon);
					const auto [toggle, view] = ::Settings::AddSeparatedToggle(
						row,
						st::settingsButtonNoIcon,
						rule.enabled);
					toggle->clicks() | rpl::on_next([=] {
						const auto next = !view->checked();
						MediaRadar::setRadarRuleEnabled(rule.id, next);
						view->setChecked(next, anim::type::normal);
					}, toggle->lifetime());
					row->setClickedCallback([=] {
						const auto next = !view->checked();
						MediaRadar::setRadarRuleEnabled(rule.id, next);
						view->setChecked(next, anim::type::normal);
					});
					row->events(
					) | rpl::on_next([=](not_null<QEvent*> e) {
						if (e->type() != QEvent::ContextMenu) {
							return;
						}
						const auto ce = static_cast<QContextMenuEvent*>(e.get());
						e->accept();
						const auto menu = new ::Ui::PopupMenu(
							box.get(),
							st::popupMenuWithIcons);
						menu->deleteOnHide(true);
						menu->addAction(
							rule.enabled
								? Spark::Tr(
									"Pause Rule",
									"Приостановить правило",
									"Regel pausieren")
								: Spark::Tr(
									"Enable Rule",
									"Включить правило",
									"Regel aktivieren"),
							[=] {
								MediaRadar::setRadarRuleEnabled(
									rule.id,
									!rule.enabled);
								(*rebuildRules)();
							},
							&st::menuIconEdit);
						menu->addAction(
							Spark::Tr(
								"Delete Rule",
								"Удалить правило",
								"Regel löschen"),
							[=] {
								MediaRadar::removeRadarRule(rule.id);
								box->showToast(Spark::Tr(
									"Radar rule deleted.",
									"Правило радара удалено.",
									"Radar-Regel gelöscht."));
								(*rebuildRules)();
							},
							&st::menuIconDelete);
						menu->popup(::Ui::PopupMenu::ConstrainToParentScreen(
							menu,
							ce->globalPos()));
					}, row->lifetime());
				}
			}
			if (rl->width() > 0) {
				rl->resizeToWidth(rl->width());
			}
		};

		*rebuildFeed = [=] {
			const auto fl = *feedLayout;
			if (!fl) {
				return;
			}
			fl->clear();
			const auto query = searchField->getLastText().trimmed();
			const auto hits = MediaRadar::radarHits(accountId, query, 200);
			if (hits.empty()) {
				fl->add(
					object_ptr<::Ui::FlatLabel>(
						fl,
						query.isEmpty()
							? Spark::Tr(
								"No radar hits captured for this account yet.",
								"Для этого аккаунта пока нет срабатываний радара.",
								"Für dieses Konto wurden noch keine Radar-Treffer erfasst.")
							: Spark::Tr(
								"No radar hits match your search.",
								"Нет срабатываний, соответствующих поиску.",
								"Keine Radar-Treffer entsprechen deiner Suche."),
						st::boxLabel),
					st::boxRowPadding);
			} else {
				for (const auto &hit : hits) {
					const auto ruleLabel = hit.matchedRule.isEmpty()
						? Spark::Tr("Match", "Совпадение", "Treffer")
						: hit.matchedRule;
					const auto peerLabel = hit.peerName.isEmpty()
						? Spark::Tr("Chat %1", "Чат %1", "Chat %1").arg(hit.peerId)
						: hit.peerName;
					const auto senderLabel = hit.senderName.isEmpty()
						? Spark::Tr("Unknown", "Неизвестный", "Unbekannt")
						: hit.senderName;
					const auto header = u"[%1] · %2 · %3 · %4"_q.arg(
						ruleLabel,
						peerLabel,
						senderLabel,
						FormatLocalTimestamp(hit.msgDate));

					const auto row = ::Settings::AddButtonWithLabel(
						fl,
						rpl::single(header),
						Spark::TrValue("Jump", "Перейти", "Springen"),
						st::settingsButtonNoIcon);
					row->setClickedCallback([=] {
						const auto ctrl = weakController.get();
						if (!ctrl) {
							return;
						}
						const auto peer = ctrl->session().data().peerLoaded(
							ToTdPeerId(hit.peerId));
						if (!peer) {
							box->showToast(Spark::Tr(
								"Chat is not loaded in this session yet.",
								"Чат ещё не загружен в этой сессии.",
								"Der Chat ist in dieser Sitzung noch nicht geladen."));
							return;
						}
						ctrl->showPeerHistory(
							peer,
							Window::SectionShow::Way::Forward,
							::MsgId(hit.msgId));
						box->closeBox();
					});

					const auto snippet = hit.messageText.trimmed().left(220);
					if (!snippet.isEmpty()) {
						fl->add(
							object_ptr<::Ui::FlatLabel>(
								fl,
								snippet,
								st::boxDividerLabel),
							st::boxRowPadding);
					}
				}
			}
			if (fl->width() > 0) {
				fl->resizeToWidth(fl->width());
			}
		};

		searchField->changes() | rpl::on_next([=] {
			(*rebuildFeed)();
		}, box->lifetime());

		MediaRadar::radarChanged(
		) | rpl::on_next([=] {
			crl::on_main(box, [=] {
				(*rebuildRules)();
				(*rebuildFeed)();
			});
		}, box->lifetime());

		MediaRadar::radarHitRecorded(
		) | rpl::on_next([=](const RadarHit &) {
			crl::on_main(box, [=] {
				(*rebuildFeed)();
			});
		}, box->lifetime());

		Spark::UiLangChanged(
		) | rpl::on_next([=] {
			crl::on_main(box, [=] {
				(*rebuildRules)();
				(*rebuildFeed)();
			});
		}, box->lifetime());

		(*rebuildRules)();
		(*rebuildFeed)();

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowDripSendBox(
		not_null<Window::SessionController*> controller,
		PeerId peerId,
		const QString &initialText) {
	if (SparkSettings::streamerMode()) {
		controller->showToast(Spark::Tr(
			"Drip send is disabled while Streamer Mode is active.",
			"Интервальная отправка отключена в режиме стримера.",
			"Zeitversetztes Senden ist im Streamer-Modus deaktiviert."));
		return;
	}
	const auto peer = controller->session().data().peerLoaded(
		ToTdPeerId(peerId));
	if (!peer) {
		controller->showToast(Spark::Tr(
			"Chat is not loaded in this session.",
			"Чат не загружен в этой сессии.",
			"Der Chat ist in dieser Sitzung nicht geladen."));
		return;
	}
	if (!::Data::CanSendAnything(peer)) {
		controller->showToast(Spark::Tr(
			"You cannot send messages to this chat.",
			"Вы не можете отправлять сообщения в этот чат.",
			"Du kannst keine Nachrichten an diesen Chat senden."));
		return;
	}

	const auto accountId = AccountIdForController(controller);
	const auto peerName = peer->name();
	const auto weakController = base::make_weak(controller.get());

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Drip Send Queue · %1",
			"Очередь интервальной отправки · %1",
			"Zeitversetzte Sendewarteschlange · %1"
		) | rpl::map([peerName](const QString &title) {
			return title.arg(peerName);
		}));
		box->setWidth(st::boxWideWidth);

		const auto textField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Enter multi-line messages or paragraphs...",
					"Введите сообщения построчно или абзацами...",
					"Mehrzeilige Nachrichten oder Absätze eingeben..."),
				initialText),
			st::boxRowPadding);
		textField->setMinHeight(130);
		textField->setMaxHeight(260);
		box->setFocusCallback([=] {
			textField->setFocusFast();
		});

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Split Mode",
				"Режим разделения",
				"Aufteilungsmodus"));

		const auto splitGroup = std::make_shared<
			::Ui::RadioenumGroup<DripSplitMode>>(DripSplitMode::Lines);
		box->addRow(
			object_ptr<::Ui::Radioenum<DripSplitMode>>(
				box,
				splitGroup,
				DripSplitMode::Lines,
				Spark::Tr(
					"Split by Non-Empty Lines",
					"Разделить по непустым строкам",
					"Nach nicht-leeren Zeilen aufteilen"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<DripSplitMode>>(
				box,
				splitGroup,
				DripSplitMode::Paragraphs,
				Spark::Tr(
					"Split by Blank-Line Paragraphs",
					"Разделить по абзацам (пустая строка)",
					"Nach Absätzen (Leerzeile) aufteilen"),
				st::defaultCheckbox),
			st::boxRowPadding);

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Spacing Interval",
				"Интервал отправки",
				"Sendeintervall"));

		const auto intervalGroup = std::make_shared<
			::Ui::RadioenumGroup<int>>(3);
		for (const auto sec : { 2, 3, 5, 10 }) {
			box->addRow(
				object_ptr<::Ui::Radioenum<int>>(
					box,
					intervalGroup,
					sec,
					Spark::Tr(
						"Every %1s",
						"Каждые %1 с",
						"Alle %1 Sek.").arg(sec),
					st::defaultCheckbox),
				st::boxRowPadding);
		}

		::Ui::AddSkip(layout);
		const auto previewLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::Tr(
					"Enter text above to preview drip queue.",
					"Введите текст выше для предпросмотра очереди.",
					"Gib oben Text ein, um die Warteschlange anzuzeigen."),
				st::boxLabel),
			st::boxRowPadding);

		const auto updatePreview = [=] {
			auto truncated = false;
			const auto chunks = SplitDripChunks(
				textField->getLastText(),
				splitGroup->current(),
				&truncated);
			const auto count = int(chunks.size());
			const auto interval = std::clamp(
				intervalGroup->current(),
				kMinDripIntervalSec,
				kMaxDripIntervalSec);
			if (count <= 0) {
				previewLabel->setText(Spark::Tr(
					"Enter text above to preview drip queue.",
					"Введите текст выше для предпросмотра очереди.",
					"Gib oben Text ein, um die Warteschlange anzuzeigen."));
			} else {
				const auto totalSec = (count > 1) ? (count - 1) * interval : 0;
				auto msg = (count == 1)
					? Spark::Tr(
						"Will send 1 message over ~%1s",
						"Будет отправлено 1 сообщение за ~%1 с",
						"Es wird 1 Nachricht in ~%1 Sek. gesendet").arg(
						QString::number(totalSec))
					: Spark::Tr(
						"Will send %1 messages over ~%2s",
						"Будет отправлено сообщений: %1 (за ~%2 с)",
						"Es werden %1 Nachrichten in ~%2 Sek. gesendet").arg(
						QString::number(count),
						QString::number(totalSec));
				if (truncated) {
					msg += Spark::Tr(
						" (capped at %1 parts)",
						" (ограничено %1 частями)",
						" (auf %1 Teile begrenzt)").arg(kMaxDripChunks);
				}
				previewLabel->setText(msg);
			}
		};

		textField->changes() | rpl::on_next(updatePreview, box->lifetime());
		splitGroup->changes() | rpl::on_next([=](DripSplitMode) {
			updatePreview();
		}, box->lifetime());
		intervalGroup->changes() | rpl::on_next([=](int) {
			updatePreview();
		}, box->lifetime());
		Spark::UiLangChanged() | rpl::on_next(updatePreview, box->lifetime());
		updatePreview();

		::Ui::AddSkip(layout);
		::Ui::AddDividerText(
			layout,
			Spark::TrValue(
				"Opt-in staggered local queue (max 50 parts). Respects "
				"session detachment and can be cancelled in one click.",
				"Локальная очередь постепенной отправки (макс. 50 частей). "
				"Учитывает отключение сессии и отменяется в один клик.",
				"Optionale zeitversetzte lokale Warteschlange (max. 50 Teile). "
				"Berücksichtigt Sitzungstrennung und lässt sich mit einem Klick abbrechen."));

		if (HasActiveDripQueue(accountId)) {
			box->addLeftButton(
				Spark::TrValue(
					"Cancel Active Drip Queue",
					"Отменить активную очередь",
					"Aktive Warteschlange abbrechen"),
				[=] {
					CancelActiveDripQueue(accountId);
					box->showToast(Spark::Tr(
						"Active drip queue cancelled.",
						"Активная очередь отправки отменена.",
						"Aktive Sendewarteschlange abgebrochen."));
					box->closeBox();
				});
		}

		box->addButton(
			Spark::TrValue(
				"Start Drip Send",
				"Запустить отправку",
				"Senden starten"),
			[=] {
				const auto ctrl = weakController.get();
				if (!ctrl) {
					box->closeBox();
					return;
				}
				if (SparkSettings::streamerMode()) {
					box->showToast(Spark::Tr(
						"Drip send is disabled while Streamer Mode is active.",
						"Интервальная отправка отключена в режиме стримера.",
						"Zeitversetztes Senden ist im Streamer-Modus deaktiviert."));
					return;
				}
				auto truncated = false;
				auto chunks = SplitDripChunks(
					textField->getLastText(),
					splitGroup->current(),
					&truncated);
				if (chunks.empty()) {
					textField->showError();
					box->showToast(Spark::Tr(
						"Enter at least one non-empty message part.",
						"Введите хотя бы одну непустую часть сообщения.",
						"Gib mindestens einen nicht-leeren Nachrichtenteil ein."));
					return;
				}

				CancelActiveDripQueue(accountId);

				const auto interval = std::clamp(
					intervalGroup->current(),
					kMinDripIntervalSec,
					kMaxDripIntervalSec);
				const auto count = int(chunks.size());

				auto state = std::make_unique<DripQueueState>();
				state->session = base::make_weak(&ctrl->session());
				state->peerId = peerId;
				state->chunks = std::move(chunks);
				state->intervalSec = interval;
				state->timer.setCallback([accountId] {
					ProcessDripTick(accountId);
				});

				DripQueues().insert_or_assign(accountId, std::move(state));
				ProcessDripTick(accountId);

				if (count == 1) {
					ctrl->showToast(Spark::Tr(
						"Sent 1 message.",
						"Отправлено 1 сообщение.",
						"1 Nachricht gesendet."));
				} else {
					ctrl->showToast(Spark::Tr(
						"Started drip send: %1 parts every %2s%3.",
						"Запущена интервальная отправка: %1 ч. каждые %2 с%3.",
						"Zeitversetztes Senden gestartet: %1 Teile alle %2 Sek.%3."
					).arg(
						QString::number(count),
						QString::number(interval),
						truncated
							? Spark::Tr(
								" (capped at 50)",
								" (лимит 50)",
								" (auf 50 begrenzt)")
							: QString()));
				}
				box->closeBox();
			});

		box->addButton(
			Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
			[=] {
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

bool HasActiveDripQueue(AccountId accountId) {
	auto &queues = DripQueues();
	const auto it = queues.find(accountId);
	if (it == queues.end()) {
		return false;
	}
	if (!it->second || !it->second->session || it->second->chunks.empty()) {
		if (it->second) {
			it->second->timer.cancel();
		}
		queues.erase(it);
		return false;
	}
	return true;
}

void CancelActiveDripQueue(AccountId accountId) {
	auto &queues = DripQueues();
	const auto it = queues.find(accountId);
	if (it != queues.end()) {
		if (it->second) {
			it->second->timer.cancel();
		}
		queues.erase(it);
	}
}

void ShowAudioMiniPlayer() {
	if (SparkSettings::streamerMode()) {
		if (gMiniPlayer) {
			gMiniPlayer->hide();
			gMiniPlayer->close();
		}
		return;
	}
	if (!gMiniPlayer) {
		gMiniPlayer = new AudioMiniPlayerWidget();
		QObject::connect(
			QGuiApplication::instance(),
			&QCoreApplication::aboutToQuit,
			gMiniPlayer,
			&QObject::deleteLater);
	}
	gMiniPlayer->ensureVisibleAndPositioned();
}

void ToggleAudioMiniPlayer() {
	if (IsAudioMiniPlayerVisible()) {
		gMiniPlayer->hide();
		return;
	}
	ShowAudioMiniPlayer();
}

bool IsAudioMiniPlayerVisible() {
	return gMiniPlayer && gMiniPlayer->isVisible();
}

void ShowAppearanceMaterialAndMonoBox(
		not_null<Window::SessionController*> controller) {
	MediaRadar::ensureLoaded();
	const auto initialMaterial = MediaRadar::windowBackdropMaterial();
	const auto initialMono = MediaRadar::customMonoFontFamily();

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Window Material & Monospace Font",
			"Материал окна и моноширинный шрифт",
			"Fenstermaterial & Monospace-Schrift"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Windows 11 Backdrop Material",
				"Материал фона Windows 11",
				"Windows 11-Hintergrundmaterial"));

		const auto materialGroup = std::make_shared<
			::Ui::RadioenumGroup<WindowBackdropMaterial>>(initialMaterial);
		box->addRow(
			object_ptr<::Ui::Radioenum<WindowBackdropMaterial>>(
				box,
				materialGroup,
				WindowBackdropMaterial::Default,
				Spark::Tr(
					"Default Solid",
					"Стандартный сплошной",
					"Standard (undurchsichtig)"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<WindowBackdropMaterial>>(
				box,
				materialGroup,
				WindowBackdropMaterial::Mica,
				Spark::Tr(
					"Windows 11 Mica",
					"Windows 11 Mica",
					"Windows 11 Mica"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<WindowBackdropMaterial>>(
				box,
				materialGroup,
				WindowBackdropMaterial::Acrylic,
				Spark::Tr(
					"Windows 11 Acrylic",
					"Windows 11 Acrylic",
					"Windows 11 Acrylic"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<WindowBackdropMaterial>>(
				box,
				materialGroup,
				WindowBackdropMaterial::MicaAlt,
				Spark::Tr(
					"Windows 11 Mica Alt (Tabbed)",
					"Windows 11 Mica Alt (вкладки)",
					"Windows 11 Mica Alt (Tabbed)"),
				st::defaultCheckbox),
			st::boxRowPadding);

		materialGroup->setChangedCallback([=](WindowBackdropMaterial next) {
			MediaRadar::setWindowBackdropMaterial(next);
			box->showToast(Spark::Tr(
				"Backdrop material updated.",
				"Материал фона обновлён.",
				"Hintergrundmaterial aktualisiert."));
		});

		::Ui::AddSkip(layout);
		::Ui::AddDividerText(
			layout,
			Spark::TrValue(
				"Applies immediately on Windows 11 build 22621+ when Native "
				"Window Frame is enabled, or on window refresh.",
				"Применяется сразу в Windows 11 сборки 22621+ при включённой "
				"системной рамке окна или после обновления окна.",
				"Wird unter Windows 11 Build 22621+ sofort angewendet, wenn der "
				"native Fensterrahmen aktiviert ist, oder nach Fensteraktualisierung."));

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Monospace Font",
				"Моноширинный шрифт",
				"Monospace-Schriftart"));

		const auto monoField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Font family (empty = system default)...",
					"Семейство шрифтов (пусто = системный)...",
					"Schriftfamilie (leer = Systemstandard)..."),
				initialMono),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			monoField->setFocusFast();
		});

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"JetBrains Mono"_q),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			monoField->setText(u"JetBrains Mono"_q);
		});
		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Cascadia Code"_q),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			monoField->setText(u"Cascadia Code"_q);
		});
		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Consolas"_q),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			monoField->setText(u"Consolas"_q);
		});
		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Reset to Default",
				"Сбросить по умолчанию",
				"Auf Standard zurücksetzen"),
			st::settingsButton,
			{ &st::menuIconRestore }
		)->setClickedCallback([=] {
			monoField->setText(QString());
		});

		::Ui::AddSkip(layout);
		::Ui::AddDividerText(
			layout,
			Spark::TrValue(
				"Custom monospace font substitution applies cleanly across "
				"code blocks (restart recommended for cached font metrics).",
				"Пользовательский моноширинный шрифт применяется ко всем блокам "
				"кода (для кэша метрик шрифта рекомендуется перезапуск).",
				"Die benutzerdefinierte Monospace-Schriftart gilt für alle "
				"Codeblöcke (Neustart für zwischengespeicherte Schriftmetriken empfohlen)."));

		box->addButton(
			Spark::TrValue("Save", "Сохранить", "Speichern"),
			[=] {
				MediaRadar::setWindowBackdropMaterial(materialGroup->current());
				const auto family = monoField->getLastText().trimmed();
				MediaRadar::setCustomMonoFontFamily(family);
				box->showToast(family.isEmpty()
					? Spark::Tr(
						"Saved default appearance & monospace font.",
						"Сохранены стандартный вид и моноширинный шрифт.",
						"Standard-Darstellung & Monospace-Schrift gespeichert.")
					: Spark::Tr(
						"Saved '%1' (restart recommended for cached metrics).",
						"Сохранено «%1» (для кэша метрик рекомендуется перезапуск).",
						"„%1“ gespeichert (Neustart für zwischengespeicherte Metriken empfohlen).").arg(
						family));
				box->closeBox();
			});

		box->addButton(
			Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
			[=] {
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void SendFileAsVoiceOrVideoNote(
		not_null<Window::SessionController*> controller,
		PeerId peerId,
		bool roundVideo) {
	auto &session = controller->session();
	const auto peer = session.data().peerLoaded(ToTdPeerId(peerId));
	if (!peer) {
		controller->showToast(Spark::Tr(
			"Chat is not loaded in this session.",
			"Чат не загружен в этой сессии.",
			"Der Chat ist in dieser Sitzung nicht geladen."));
		return;
	}
	if (!::Data::CanSendAnything(peer)) {
		controller->showToast(Spark::Tr(
			"You cannot send messages to this chat.",
			"Вы не можете отправлять сообщения в этот чат.",
			"Du kannst keine Nachrichten an diesen Chat senden."));
		return;
	}

	const auto weakCtrl = base::make_weak(controller.get());
	const auto caption = roundVideo
		? Spark::Tr(
			"Select MP4 Video for Round Video Note",
			"Выберите MP4-видео для видеосообщения",
			"MP4-Video für runde Videonachricht auswählen")
		: Spark::Tr(
			"Select Audio File for Voice Message",
			"Выберите аудиофайл для голосового сообщения",
			"Audiodatei für Sprachnachricht auswählen");
	const auto filter = roundVideo
		? (Spark::Tr(
			"MP4 Video (*.mp4);;",
			"Видео MP4 (*.mp4);;",
			"MP4-Video (*.mp4);;") + ::FileDialog::AllFilesFilter())
		: (Spark::Tr(
			"Audio Files (*.ogg *.opus *.mp3 *.wav *.m4a);;",
			"Аудиофайлы (*.ogg *.opus *.mp3 *.wav *.m4a);;",
			"Audiodateien (*.ogg *.opus *.mp3 *.wav *.m4a);;")
			+ ::FileDialog::AllFilesFilter());

	::FileDialog::GetOpenPath(
		Core::App().getFileDialogParent(),
		caption,
		filter,
		crl::guard(&session, [=](::FileDialog::OpenResult &&result) {
			const auto ctrl = weakCtrl.get();
			if (!ctrl || result.paths.isEmpty() || result.paths.front().isEmpty()) {
				return;
			}
			const auto path = result.paths.front();
			const auto info = QFileInfo(path);
			if (!info.exists() || info.isDir() || info.size() <= 0) {
				ctrl->showToast(Spark::Tr(
					"Selected file is empty or unreadable.",
					"Выбранный файл пуст или нечитаем.",
					"Die ausgewählte Datei ist leer oder nicht lesbar."));
				return;
			}
			if (info.size() > kMaxVoiceOrRoundFileBytes) {
				ctrl->showToast(Spark::Tr(
					"Selected file exceeds the 64 MB voice/round note limit.",
					"Выбранный файл превышает лимит 64 МБ для голосовых/кружков.",
					"Die ausgewählte Datei überschreitet das 64-MB-Limit für Sprach-/Videonachrichten."));
				return;
			}

			auto prepared = ::Storage::PrepareMediaList(
				QStringList{ path },
				st::sendMediaPreviewSize,
				ctrl->session().premium());
			if (prepared.error != ::Ui::PreparedList::Error::None
				|| prepared.files.empty()) {
				ctrl->showToast(Spark::Tr(
					"Could not inspect selected media file.",
					"Не удалось проанализировать выбранный медиафайл.",
					"Die ausgewählte Mediendatei konnte nicht untersucht werden."));
				return;
			}

			const auto &file = prepared.files.front();
			crl::time durationMs = 0;
			bool isSquareMp4 = true;

			if (roundVideo) {
				if (!path.endsWith(u".mp4"_q, Qt::CaseInsensitive)) {
					ctrl->showToast(Spark::Tr(
						"Round video notes require an MP4 (.mp4) video file.",
						"Для видеокружков требуется видеофайл MP4 (.mp4).",
						"Für runde Videonachrichten ist eine MP4-Videodatei (.mp4) erforderlich."));
					return;
				}
				const auto video = file.information
					? std::get_if<::Ui::PreparedFileInformation::Video>(
						&file.information->media)
					: nullptr;
				if (!video || video->duration <= 0) {
					ctrl->showToast(Spark::Tr(
						"Could not decode video stream for round video note.",
						"Не удалось декодировать видеопоток для видеокружка.",
						"Der Videostream für die runde Videonachricht konnte nicht dekodiert werden."));
					return;
				}
				durationMs = video->duration;
				const auto thumbSize = video->thumbnail.size();
				isSquareMp4 = (thumbSize.width() > 0)
					&& (thumbSize.width() == thumbSize.height());
			} else {
				const auto song = file.information
					? std::get_if<::Ui::PreparedFileInformation::Song>(
						&file.information->media)
					: nullptr;
				if (song && song->duration > 0) {
					durationMs = song->duration;
				} else {
					const auto fallbackInfo = ::Media::Player::PrepareForSending(
						path,
						QByteArray());
					if (const auto fallbackSong = std::get_if<
							::Ui::PreparedFileInformation::Song>(
							&fallbackInfo.media)) {
						durationMs = fallbackSong->duration;
					}
				}
				if (durationMs <= 0) {
					ctrl->showToast(Spark::Tr(
						"Could not decode audio duration from selected file.",
						"Не удалось определить длительность аудио в выбранном файле.",
						"Die Audiodauer der ausgewählten Datei konnte nicht ermittelt werden."));
					return;
				}
			}

			QFile diskFile(path);
			if (!diskFile.open(QIODevice::ReadOnly)) {
				ctrl->showToast(Spark::Tr(
					"Failed to open selected file.",
					"Не удалось открыть выбранный файл.",
					"Die ausgewählte Datei konnte nicht geöffnet werden."));
				return;
			}
			const auto bytes = diskFile.readAll();
			if (bytes.isEmpty()) {
				ctrl->showToast(Spark::Tr(
					"Failed to read media file bytes.",
					"Не удалось прочитать данные медиафайла.",
					"Die Mediendatei konnte nicht gelesen werden."));
				return;
			}

			VoiceWaveform waveform;
			if (!roundVideo) {
				waveform = audioCountWaveform(Core::FileLocation(path), bytes);
			}

			auto action = Api::SendAction(ctrl->session().data().history(peer));
			action.clearDraft = false;
			ctrl->session().api().sendVoiceMessage(
				bytes,
				std::move(waveform),
				durationMs,
				roundVideo,
				action);

			if (roundVideo) {
				ctrl->showToast((isSquareMp4 && durationMs <= 60'000)
					? Spark::Tr(
						"Sending MP4 as round video note...",
						"Отправка MP4 как видеокружка...",
						"MP4 wird als runde Videonachricht gesendet...")
					: Spark::Tr(
						"Sending round video note (note: Telegram renders best with square 1:1 MP4 <= 60s).",
						"Отправка видеокружка (примечание: Telegram лучше всего отображает квадратные MP4 1:1 <= 60 с).",
						"Runde Videonachricht wird gesendet (Hinweis: Telegram stellt quadratische 1:1-MP4 <= 60 Sek. am besten dar)."));
			} else {
				const auto isOggOpus = path.endsWith(u".ogg"_q, Qt::CaseInsensitive)
					|| path.endsWith(u".opus"_q, Qt::CaseInsensitive)
					|| path.endsWith(u".oga"_q, Qt::CaseInsensitive);
				ctrl->showToast(isOggOpus
					? Spark::Tr(
						"Sending audio as voice message...",
						"Отправка аудио как голосового сообщения...",
						"Audio wird als Sprachnachricht gesendet...")
					: Spark::Tr(
						"Sending as voice message (note: Telegram requires .ogg/.opus for inline waveform voice bubbles).",
						"Отправка как голосового сообщения (примечание: для волновой формы Telegram требует .ogg/.opus).",
						"Wird als Sprachnachricht gesendet (Hinweis: Telegram benötigt .ogg/.opus für Wellenform-Sprachblasen)."));
			}
		}));
}

void TileSparkWindows(
		not_null<Window::SessionController*> controller,
		int panes,
		PeerData *extraPeer) {
	const auto targetPanes = std::clamp(panes, 2, 3);
	if (extraPeer != nullptr) {
		controller->showInNewWindow(Window::SeparateId(not_null{ extraPeer }));
	}

	std::vector<not_null<Window::Controller*>> windows;
	windows.reserve(targetPanes);
	const auto primary = not_null(&controller->window());
	windows.push_back(primary);

	Core::App().enumerateWindows([&](not_null<Window::Controller*> w) {
		if (int(windows.size()) >= targetPanes || w == primary) {
			return;
		}
		const auto widget = w->widget();
		if (!widget->isVisible() || widget->isHidden()) {
			return;
		}
		windows.push_back(w);
	});

	const auto screen = primary->widget()->screen()
		? primary->widget()->screen()
		: QGuiApplication::primaryScreen();
	if (!screen) {
		return;
	}
	const auto avail = screen->availableGeometry();
	if (avail.width() <= 0 || avail.height() <= 0) {
		return;
	}

	if (windows.size() == 1 && extraPeer == nullptr) {
		const auto widget = primary->widget();
		if (widget->isFullScreen()
			|| widget->isMaximized()
			|| (widget->windowState()
				& (Qt::WindowMaximized
					| Qt::WindowFullScreen
					| Qt::WindowMinimized))) {
			widget->showNormal();
		}
		widget->setGeometry(QRect(
			avail.x(),
			avail.y(),
			avail.width() / 2,
			avail.height()));
		widget->raise();
		primary->activate();
		controller->showToast(Spark::Tr(
			"Tip: Open a second chat via Chat ⋮ -> Spark: Open in 2-Pane Split, or Ctrl+Click any chat!",
			"Совет: откройте второй чат через Чат ⋮ -> Spark: 2-панельный режим или Ctrl+клик по любому чату!",
			"Tipp: Öffne einen zweiten Chat über Chat ⋮ -> Spark: 2-Spalten-Ansicht oder Strg+Klick auf einen Chat!"));
		return;
	}

	const auto count = int(windows.size());
	const auto baseW = avail.width() / count;
	for (auto i = 0; i < count; ++i) {
		const auto w = windows[i];
		const auto widget = w->widget();
		if (widget->isFullScreen()
			|| widget->isMaximized()
			|| (widget->windowState()
				& (Qt::WindowMaximized
					| Qt::WindowFullScreen
					| Qt::WindowMinimized))) {
			widget->showNormal();
		}
		const auto x = avail.x() + i * baseW;
		const auto width = (i == count - 1)
			? (avail.x() + avail.width() - x)
			: baseW;
		widget->setGeometry(QRect(x, avail.y(), width, avail.height()));
		widget->raise();
		w->activate();
	}
}

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
