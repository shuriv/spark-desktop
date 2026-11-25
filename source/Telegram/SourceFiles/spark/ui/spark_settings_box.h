#pragma once

#include "spark/spark_fwd.h"

#if defined(SPARK_DESKTOP_BUILD)
#include "base/basic_types.h"
#include "settings/settings_type.h"
#include "ui/layers/box_content.h"

#include <memory>

class QWidget;

namespace Ui {
class SettingsButton;
} // namespace Ui

namespace Spark::Ui {

[[nodiscard]] ::Settings::Type SparkSettingsId();
[[nodiscard]] ::Settings::Type SparkPrivacySettingsId();
[[nodiscard]] ::Settings::Type SparkAppearanceSettingsId();
[[nodiscard]] ::Settings::Type SparkPremiumSettingsId();
[[nodiscard]] ::Settings::Type SparkAiSettingsId();
[[nodiscard]] ::Settings::Type SparkMediaSettingsId();
[[nodiscard]] ::Settings::Type SparkPluginsSettingsId();
[[nodiscard]] ::Settings::Type SparkCrmSettingsId();
[[nodiscard]] ::Settings::Type SparkToolsSettingsId();
void ShowSparkSettingsPreLogin(QWidget *parent);
void AddSparkStarIcon(
	not_null<::Ui::SettingsButton*> button,
	bool isDrawerMenu = false);

class SparkSettingsBox final : public ::Ui::BoxContent {
public:
	explicit SparkSettingsBox(QWidget *parent, AccountId accountId = 0);
	~SparkSettingsBox() override;
	static void Show(QWidget *parent, AccountId accountId = 0);

protected:
	void prepare() override;

private:
	AccountId _accountId = 0;

};

} // namespace Spark::Ui

#else // SPARK_DESKTOP_BUILD

#include <QtWidgets/QDialog>
#include <functional>
#include <vector>
#include <rpl/lifetime.h>

class QCheckBox;
class QVBoxLayout;
class QWidget;

namespace Spark::Ui {

class SparkSettingsBox final : public QDialog {
public:
	SparkSettingsBox(QWidget *parent, AccountId accountId);
	~SparkSettingsBox() override;
	static void Show(QWidget *parent, AccountId accountId = 0);

private:
	void addToggle(
		QVBoxLayout *layout,
		const QString &name,
		const QString &label,
		std::function<bool()> read,
		std::function<void(bool)> write,
		const QString &description = {});
	void refresh();
	AccountId _accountId = 0;
	std::vector<std::pair<QCheckBox*, std::function<bool()>>> _toggles;
	rpl::lifetime _changes;

};

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
