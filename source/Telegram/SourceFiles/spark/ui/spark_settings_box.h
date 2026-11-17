#pragma once

#include "spark/spark_fwd.h"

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
	void addToggle(QVBoxLayout *layout, const QString &name, const QString &label,
		std::function<bool()> read, std::function<void(bool)> write,
		const QString &description = {});
	void refresh();
	AccountId _accountId = 0;
	std::vector<std::pair<QCheckBox*, std::function<bool()>>> _toggles;
	rpl::lifetime _changes;

};

}
