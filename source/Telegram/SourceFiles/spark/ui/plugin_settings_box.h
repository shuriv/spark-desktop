#pragma once

#include "spark/spark_types.h"

#include <QtCore/QJsonObject>
#include <QtWidgets/QDialog>

class QLabel;
class QVBoxLayout;

namespace Spark::Ui {

class PluginSettingsBox final : public QDialog {
public:
	PluginSettingsBox(QWidget *parent, PluginMeta meta, AccountId accountId);
	static void Show(QWidget *parent, const PluginMeta &meta, AccountId accountId = 0);

private:
	void render(const QJsonObject &response);
	void updateSetting(QString key, QJsonValue value);
	PluginMeta _meta;
	AccountId _accountId = 0;
	QVBoxLayout *_layout = nullptr;
	QLabel *_status = nullptr;

};

void ShowPluginManager(QWidget *parent);

}
