#pragma once

#include "spark/spark_types.h"

#include <QtCore/QJsonObject>

#if defined(SPARK_DESKTOP_BUILD)
#include "ui/layers/box_content.h"

#include <rpl/variable.h>

namespace Ui {
class VerticalLayout;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

class PluginSettingsBox final : public ::Ui::BoxContent {
public:
	PluginSettingsBox(
		QWidget *parent,
		PluginMeta meta,
		AccountId accountId = 0);
	~PluginSettingsBox() override;

	static void Show(QWidget *parent, AccountId accountId = 0);
	static void Show(
		QWidget *parent,
		const PluginMeta &meta,
		AccountId accountId = 0);

protected:
	void prepare() override;

private:
	void loadDescriptors();
	void render(const QJsonObject &response);
	void updateSetting(QString key, QJsonValue value);
	void refreshLogs();

	PluginMeta _meta;
	AccountId _accountId = 0;
	::Ui::VerticalLayout *_settingsLayout = nullptr;
	::Ui::VerticalLayout *_logsLayout = nullptr;
	rpl::variable<QString> _statusText;
	rpl::variable<bool> _pluginLoaded = false;

};

void ShowPluginManager(QWidget *parent, AccountId accountId = 0);
void ShowPluginMarketplaceBox(
	Window::SessionController *controller,
	QWidget *parent = nullptr);

} // namespace Spark::Ui

#else // SPARK_DESKTOP_BUILD

#include <QtWidgets/QDialog>

class QLabel;
class QVBoxLayout;

namespace Spark::Ui {

class PluginSettingsBox final : public QDialog {
public:
	PluginSettingsBox(QWidget *parent, PluginMeta meta, AccountId accountId);
	static void Show(QWidget *parent, AccountId accountId = 0);
	static void Show(
		QWidget *parent,
		const PluginMeta &meta,
		AccountId accountId = 0);

private:
	void render(const QJsonObject &response);
	void updateSetting(QString key, QJsonValue value);
	PluginMeta _meta;
	AccountId _accountId = 0;
	QVBoxLayout *_layout = nullptr;
	QLabel *_status = nullptr;

};

void ShowPluginManager(QWidget *parent, AccountId accountId = 0);

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
