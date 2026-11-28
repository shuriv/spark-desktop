// Spark Desktop - Curated static Cyrillic font catalog implementation.
// Every URL is commit-pinned to an official static TTF weight file with verified SHA-256.
#include "spark/fonts/spark_font_catalog.h"

#include "spark/core/spark_asset_installer.h"
#include "spark/fonts/spark_font_manager.h"
#include "spark/spark_i18n.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>

namespace Spark {

qint64 FontCatalogEntry::totalBytes() const {
	qint64 sum = 0;
	for (const auto &f : files) {
		sum += f.bytes;
	}
	return sum;
}

const QVector<FontCatalogEntry> &FontCatalog::entries() {
	static const QVector<FontCatalogEntry> kEntries = {
		// ---- UI Fonts (6 Cyrillic-verified static TTF families) -----------
		{
			QStringLiteral("sourcesans3"),
			QStringLiteral("Source Sans 3"),
			QStringLiteral("Source Sans 3"),
			FontRoleKind::Ui,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("Clean humanist UI sans with full Cyrillic (4 static weights)."),
			QStringLiteral("Чистый интерфейсный шрифт с полной кириллицей (4 статических начертания)."),
			QStringLiteral("Klare UI-Serifenlose mit vollem Kyrillisch (4 statische Schnitte)."),
			{
				{
					QStringLiteral("SourceSans3-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/adobe-fonts/source-sans/87b37a2daaed80fcb8e8ccb0085c4d72ddade12e/TTF/SourceSans3-Regular.ttf"),
					431196,
					QStringLiteral("4644c81b86ec9caaa76b634889968ed3c4f4f52f054855933acc7c2b21e53b0f"),
				},
				{
					QStringLiteral("SourceSans3-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/adobe-fonts/source-sans/87b37a2daaed80fcb8e8ccb0085c4d72ddade12e/TTF/SourceSans3-Medium.ttf"),
					424748,
					QStringLiteral("a7af35c1cab5dd0b29d742f86f2edfdf83fa7ec213643e765c5c51a2dc24edbc"),
				},
				{
					QStringLiteral("SourceSans3-Semibold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/adobe-fonts/source-sans/87b37a2daaed80fcb8e8ccb0085c4d72ddade12e/TTF/SourceSans3-Semibold.ttf"),
					425904,
					QStringLiteral("a3f4f8dcf343a8f24dc61951de93f3ba1558b15cd250ba24af8a40e957081b7d"),
				},
				{
					QStringLiteral("SourceSans3-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/adobe-fonts/source-sans/87b37a2daaed80fcb8e8ccb0085c4d72ddade12e/TTF/SourceSans3-Bold.ttf"),
					428176,
					QStringLiteral("9214b9d95e4231c609802815c2646c98174e2102d0d37f88978a7f8e71006e6a"),
				},
			},
		},
		{
			QStringLiteral("roboto"),
			QStringLiteral("Roboto"),
			QStringLiteral("Roboto"),
			FontRoleKind::Ui,
			QStringLiteral("Apache-2.0"),
			QStringLiteral("Crisp geometric-neo-grotesque UI font with hinted Cyrillic."),
			QStringLiteral("Чёткий геометрический UI-шрифт с хинтингом кириллицы."),
			QStringLiteral("Scharfe UI-Schriftart mit vollständigem Kyrillisch."),
			{
				{
					QStringLiteral("Roboto-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/googlefonts/roboto/38062f4b4a0be4346d07a928408da21602545e9e/src/hinted/Roboto-Regular.ttf"),
					515100,
					QStringLiteral("56a45233d29f11b4dfb86d248e921939d115778f87325e7ae8cc108383d6664d"),
				},
				{
					QStringLiteral("Roboto-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/googlefonts/roboto/38062f4b4a0be4346d07a928408da21602545e9e/src/hinted/Roboto-Medium.ttf"),
					511592,
					QStringLiteral("2879a5ecb7fbfa13a7fc3e2cdd7fecbf73aa45e91b541dfdfa2c442eed0aac21"),
				},
				{
					QStringLiteral("Roboto-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/googlefonts/roboto/38062f4b4a0be4346d07a928408da21602545e9e/src/hinted/Roboto-Bold.ttf"),
					514260,
					QStringLiteral("61f89f8db49261c2f6106e8dccc35df7b2f7ed909020db40a3fc905e95f99334"),
				},
			},
		},
		{
			QStringLiteral("firasans"),
			QStringLiteral("Fira Sans"),
			QStringLiteral("Fira Sans"),
			FontRoleKind::Ui,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("High-legibility screen UI sans by Mozilla with full Cyrillic."),
			QStringLiteral("Высокочитаемый экранный шрифт Mozilla с полной кириллицей."),
			QStringLiteral("Sehr gut lesbare Bildschirm-Schrift von Mozilla mit Kyrillisch."),
			{
				{
					QStringLiteral("FiraSans-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/firasans/FiraSans-Regular.ttf"),
					456996,
					QStringLiteral("c29556a2719bf613ef3d5e070e40d903a8965d9c081beca1375dc1e6e0f93c23"),
				},
				{
					QStringLiteral("FiraSans-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/firasans/FiraSans-Medium.ttf"),
					457248,
					QStringLiteral("cbc1842cbed8c1d1146ba7c9db97d8f28c9bedfd25f41c5b0e1259ca48622328"),
				},
				{
					QStringLiteral("FiraSans-SemiBold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/firasans/FiraSans-SemiBold.ttf"),
					489028,
					QStringLiteral("db0321f83eb3e9f527b8af384a1b3fefdc1039cf2b06fd39b3f61492bda9561c"),
				},
				{
					QStringLiteral("FiraSans-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/firasans/FiraSans-Bold.ttf"),
					489720,
					QStringLiteral("a4d8e149ecdd4874a0726eb0af894488b3b31c423d6b0017c8f415ed1b795b45"),
				},
			},
		},
		{
			QStringLiteral("ibmplexsans"),
			QStringLiteral("IBM Plex Sans"),
			QStringLiteral("IBM Plex Sans"),
			FontRoleKind::Ui,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("Modern technical UI typeface with balanced Cyrillic proportions."),
			QStringLiteral("Современный технический шрифт IBM с отличной кириллицей."),
			QStringLiteral("Moderne technische UI-Schrift mit ausgewogenem Kyrillisch."),
			{
				{
					QStringLiteral("IBMPlexSans-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/IBM/plex/ba3013d72a8419a22c758cc51c44e04ac7ea565b/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-Regular.ttf"),
					207768,
					QStringLiteral("b47ebd72b5ce53b60f909033ff84d6fc12358cc147e2981f8c321ad3f36246b6"),
				},
				{
					QStringLiteral("IBMPlexSans-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/IBM/plex/ba3013d72a8419a22c758cc51c44e04ac7ea565b/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-Medium.ttf"),
					209592,
					QStringLiteral("a494d5a69fa094f7071a9ffbc98e86c85337d1a29f3fc1ff7c2e1c46161ddf27"),
				},
				{
					QStringLiteral("IBMPlexSans-SemiBold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/IBM/plex/ba3013d72a8419a22c758cc51c44e04ac7ea565b/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-SemiBold.ttf"),
					209768,
					QStringLiteral("c51119b25f4a296da2b66edf3201b9aa1735091ed7efc1fca0313346f3851a4d"),
				},
				{
					QStringLiteral("IBMPlexSans-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/IBM/plex/ba3013d72a8419a22c758cc51c44e04ac7ea565b/packages/plex-sans/fonts/complete/ttf/IBMPlexSans-Bold.ttf"),
					207396,
					QStringLiteral("22f59d358e8b9b9fb38ac6ee26a7ea7263ffa1c89a9056c101acff5add91f5d6"),
				},
			},
		},
		{
			QStringLiteral("ptsans"),
			QStringLiteral("PT Sans"),
			QStringLiteral("PT Sans"),
			FontRoleKind::Ui,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("Purpose-built Russian/Cyrillic UI sans by ParaType."),
			QStringLiteral("Фирменный шрифт ParaType, созданный специально для кириллицы."),
			QStringLiteral("Speziell für Kyrillisch entworfene Sans-Serif von ParaType."),
			{
				{
					QStringLiteral("PT_Sans-Web-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/ptsans/PT_Sans-Web-Regular.ttf"),
					442960,
					QStringLiteral("9cc831490532009bae2b3ce0d39c62adfc889060beb421593bfd9d2396d0f10a"),
				},
				{
					QStringLiteral("PT_Sans-Web-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/ptsans/PT_Sans-Web-Bold.ttf"),
					470240,
					QStringLiteral("3128bd5ecf01816e59a23d54c57a7a6b14615b07db53ff277c77376010265b05"),
				},
			},
		},
		{
			QStringLiteral("ubuntu"),
			QStringLiteral("Ubuntu"),
			QStringLiteral("Ubuntu"),
			FontRoleKind::Ui,
			QStringLiteral("UFL-1.0"),
			QStringLiteral("Friendly rounded humanist desktop UI font with Cyrillic."),
			QStringLiteral("Мягкий десктопный шрифт Ubuntu с полной поддержкой кириллицы."),
			QStringLiteral("Freundliche Desktop-UI-Schriftart mit vollem Kyrillisch."),
			{
				{
					QStringLiteral("Ubuntu-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ufl/ubuntu/Ubuntu-Regular.ttf"),
					351884,
					QStringLiteral("3128df86a31805618436d0ae5651ba4285d0c9de0a39057d025f64ee33bceb64"),
				},
				{
					QStringLiteral("Ubuntu-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ufl/ubuntu/Ubuntu-Medium.ttf"),
					339360,
					QStringLiteral("3cd952b8b52581e48a8fa95b31c8829c2baa41b635042a69587d57f98092961e"),
				},
				{
					QStringLiteral("Ubuntu-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ufl/ubuntu/Ubuntu-Bold.ttf"),
					331612,
					QStringLiteral("679b5c1e09cab3156bb8ef529735f9382bf31ca7ac737382ab959297f8d82ad4"),
				},
			},
		},
		// ---- Monospace Fonts (5 Cyrillic-verified static TTF families) ----
		{
			QStringLiteral("jetbrainsmono"),
			QStringLiteral("JetBrains Mono"),
			QStringLiteral("JetBrains Mono"),
			FontRoleKind::Monospace,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("Developer monospace with tall x-height and full Cyrillic."),
			QStringLiteral("Шрифт для кода от JetBrains с отличной читаемостью и кириллицей."),
			QStringLiteral("Entwickler-Monospace mit hoher x-Höhe und vollem Kyrillisch."),
			{
				{
					QStringLiteral("JetBrainsMono-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/JetBrains/JetBrainsMono/19371302b95d218af43299bce79ddbddd0bc364d/fonts/ttf/JetBrainsMono-Regular.ttf"),
					270224,
					QStringLiteral("e6fd0d7e91550b3ed2b735d4312474362c4716edc4fc0577a0f61ed782d5aed1"),
				},
				{
					QStringLiteral("JetBrainsMono-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/JetBrains/JetBrainsMono/19371302b95d218af43299bce79ddbddd0bc364d/fonts/ttf/JetBrainsMono-Medium.ttf"),
					270316,
					QStringLiteral("d16e6dc99672734698d629705f617c79f6eb6040f5113efe3a145204dc988109"),
				},
				{
					QStringLiteral("JetBrainsMono-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/JetBrains/JetBrainsMono/19371302b95d218af43299bce79ddbddd0bc364d/fonts/ttf/JetBrainsMono-Bold.ttf"),
					274096,
					QStringLiteral("d22c4f3821d725eb01210d278d95dfcfcaadc34699a06658d47c8a5cc5830ada"),
				},
			},
		},
		{
			QStringLiteral("firamono"),
			QStringLiteral("Fira Mono"),
			QStringLiteral("Fira Mono"),
			FontRoleKind::Monospace,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("Clean static monospace companion to Fira Sans with Cyrillic."),
			QStringLiteral("Чёткий моноширинный шрифт семейства Fira с кириллицей."),
			QStringLiteral("Klare statische Monospace-Schrift passend zu Fira Sans."),
			{
				{
					QStringLiteral("FiraMono-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/firamono/FiraMono-Regular.ttf"),
					174596,
					QStringLiteral("2e00b0cf3106a3d792f35711b7722740b76c02ee7300ea8c60f940584b7a8ac9"),
				},
				{
					QStringLiteral("FiraMono-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/firamono/FiraMono-Medium.ttf"),
					173428,
					QStringLiteral("a5bc1a2db2f65946049de615ecc08603d788eb0c02b520f4ed95f05a5cc58532"),
				},
				{
					QStringLiteral("FiraMono-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/firamono/FiraMono-Bold.ttf"),
					206488,
					QStringLiteral("61f0ca3ae72a83deb807040f314e1b8b4e40b08213df243db9fd430095cab305"),
				},
			},
		},
		{
			QStringLiteral("ibmplexmono"),
			QStringLiteral("IBM Plex Mono"),
			QStringLiteral("IBM Plex Mono"),
			FontRoleKind::Monospace,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("Crisp engineered monospace matching IBM Plex Sans."),
			QStringLiteral("Инженерный моноширинный шрифт IBM в пару к IBM Plex Sans."),
			QStringLiteral("Präzise Monospace-Schrift passend zu IBM Plex Sans."),
			{
				{
					QStringLiteral("IBMPlexMono-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/ibmplexmono/IBMPlexMono-Regular.ttf"),
					135580,
					QStringLiteral("6a3412f058c7d8dfd9170c41e85ade48e5156ecb89356110ca57a0a27734af46"),
				},
				{
					QStringLiteral("IBMPlexMono-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/ibmplexmono/IBMPlexMono-Medium.ttf"),
					136704,
					QStringLiteral("a9b4c49bb299e05b5f6c481e7fb5e78943d2793249a0c8874ab574a2d1ea6755"),
				},
				{
					QStringLiteral("IBMPlexMono-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/ibmplexmono/IBMPlexMono-Bold.ttf"),
					137784,
					QStringLiteral("ac27abd6450a64dd94467580a02fe6235156d5b92f2926ebbc8e7489df64e0be"),
				},
			},
		},
		{
			QStringLiteral("sourcecodepro"),
			QStringLiteral("Source Code Pro"),
			QStringLiteral("Source Code Pro"),
			FontRoleKind::Monospace,
			QStringLiteral("OFL-1.1"),
			QStringLiteral("Adobe classic static code font with clear punctuation & Cyrillic."),
			QStringLiteral("Классический шрифт Adobe для кода с чёткой пунктуацией и кириллицей."),
			QStringLiteral("Klassische Adobe-Codeschrift mit klarer Zeichensetzung und Kyrillisch."),
			{
				{
					QStringLiteral("SourceCodePro-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/adobe-fonts/source-code-pro/803b7e23ec97ae58b6232ea76519a76d428ba268/TTF/SourceCodePro-Regular.ttf"),
					210312,
					QStringLiteral("74bd80d3e42a08517cd7e1108ba3d86f2da29ac0f3065be95e0357956ab9db37"),
				},
				{
					QStringLiteral("SourceCodePro-Medium.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/adobe-fonts/source-code-pro/803b7e23ec97ae58b6232ea76519a76d428ba268/TTF/SourceCodePro-Medium.ttf"),
					205728,
					QStringLiteral("f9dbc746f60c83f5cb1503b19f90729d8195cab6bb67f2b861d4eb257ed86536"),
				},
				{
					QStringLiteral("SourceCodePro-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/adobe-fonts/source-code-pro/803b7e23ec97ae58b6232ea76519a76d428ba268/TTF/SourceCodePro-Bold.ttf"),
					206804,
					QStringLiteral("b2095e0d657e6d28dc32444a9dacabab0c9241d0bf39d96371756cc9bdbc3a5f"),
				},
			},
		},
		{
			QStringLiteral("cousine"),
			QStringLiteral("Cousine"),
			QStringLiteral("Cousine"),
			FontRoleKind::Monospace,
			QStringLiteral("Apache-2.0"),
			QStringLiteral("Metric-compatible Courier replacement with crisp Cyrillic glyphs."),
			QStringLiteral("Метрическая замена Courier с чистой и ровной кириллицей."),
			QStringLiteral("Metrikkompatibler Courier-Ersatz mit klarem Kyrillisch."),
			{
				{
					QStringLiteral("Cousine-Regular.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/cousine/Cousine-Regular.ttf"),
					296856,
					QStringLiteral("1da22250675fc4c42fcf3a9736c44bc0570516105331443b663fd5cfbd1412fe"),
				},
				{
					QStringLiteral("Cousine-Bold.ttf"),
					QStringLiteral("https://raw.githubusercontent.com/google/fonts/5026800714d07231937d92eb4cceabf06e05d74e/ofl/cousine/Cousine-Bold.ttf"),
					298048,
					QStringLiteral("17c8a7245156d2253531c9e529474937b09d9f641c5ae7695c5e33f22822eef4"),
				},
			},
		},
	};
	return kEntries;
}

const FontCatalogEntry *FontCatalog::findById(const QString &id) {
	for (const auto &entry : entries()) {
		if (entry.id == id) {
			return &entry;
		}
	}
	return nullptr;
}

QString FontCatalog::installDirFor(const FontCatalogEntry &entry) {
	return FontManager::catalogFontsDir() + QLatin1Char('/') + entry.id;
}

bool FontCatalog::isInstalled(const FontCatalogEntry &entry) {
	if (entry.files.isEmpty()) {
		return false;
	}
	const auto dir = installDirFor(entry);
	for (const auto &f : entry.files) {
		const QFileInfo fi(dir + QLatin1Char('/') + f.fileName);
		if (!fi.exists() || !fi.isFile() || fi.size() <= 0) {
			return false;
		}
	}
	return true;
}

QString FontCatalog::transferIdFor(const QString &entryId) {
	return QStringLiteral("font:") + entryId;
}

bool FontCatalog::enqueueInstall(
		const FontCatalogEntry &entry,
		QString *outError) {
	const auto dir = installDirFor(entry);
	QDir().mkpath(dir);

	AssetInstallRequest req;
	req.id = transferIdFor(entry.id);
	req.displayName = entry.displayName;
	req.reserveFreeBytes = qint64(32) * 1024 * 1024;
	req.files.reserve(entry.files.size());
	for (const auto &f : entry.files) {
		AssetFileSpec spec;
		spec.url = f.url;
		spec.targetPath = dir + QLatin1Char('/') + f.fileName;
		spec.expectedSha256 = f.sha256;
		spec.expectedBytes = f.bytes;
		spec.magicValidator = &AssetInstaller::validateFontMagic;
		req.files.push_back(std::move(spec));
	}
	return AssetInstaller::instance().enqueue(std::move(req), outError);
}

bool FontCatalog::removeInstalled(
		const FontCatalogEntry &entry,
		QString *outError) {
	const auto dirPath = installDirFor(entry);
	QDir dir(dirPath);
	if (!dir.exists()) {
		return true;
	}
	if (!dir.removeRecursively()) {
		if (outError) {
			*outError = Spark::Tr(
				"Could not delete font files (currently in use).",
				"Не удалось удалить файлы шрифта (используются системой).",
				"Schriftdateien konnten nicht gelöscht werden (derzeit in Verwendung).");
		}
		return false;
	}
	if (FontManager::uiFontFamily().compare(entry.qtFamilyName, Qt::CaseInsensitive) == 0) {
		FontManager::setUiFontFamily(QString());
	}
	if (FontManager::monoFontFamily().compare(entry.qtFamilyName, Qt::CaseInsensitive) == 0) {
		FontManager::setMonoFontFamily(QString());
	}
	return true;
}

} // namespace Spark
