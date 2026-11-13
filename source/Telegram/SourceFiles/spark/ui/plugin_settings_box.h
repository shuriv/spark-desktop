// Spark Desktop - Module C: native plugin-settings UI.
//
// Maps the Python SDK ui.settings descriptors (Header, Switch, Input,
// Selector, Divider, Text) onto tdesktop's Ui::VerticalLayout builders in the
// SPARK_DESKTOP_BUILD branch, and onto plain Qt6 widgets in the standalone
// branch. Changes persist through Spark::Storage::setPluginSetting.
#pragma once

#include "spark/spark_types.h"

#if defined(SPARK_DESKTOP_BUILD)
#  include "ui/layers/box_content.h"
#  include "ui/wrap/vertical_layout.h"
#  include "ui/wrap/slide_wrap.h"
#  include "ui/widgets/fields/input_field.h"
#  include "ui/widgets/buttons.h"
#else
#  include <QtWidgets/QDialog>
#endif

#include <QtCore/QJsonObject>
#include <QtCore/QString>

class QVBoxLayout;
class QWidget;

namespace Spark {
namespace Ui {

class PluginSettingsBox final
#if defined(SPARK_DESKTOP_BUILD)
	: public ::Ui::BoxContent
#else
	: public QDialog
#endif
{
public:
	explicit PluginSettingsBox(QWidget *parent, const PluginMeta &meta);
	~PluginSettingsBox() override;

	static void Show(QWidget *parent, const PluginMeta &meta);

#if defined(SPARK_DESKTOP_BUILD)
protected:
	void prepare() override;
#endif

private:
	PluginMeta _meta;
#if !defined(SPARK_DESKTOP_BUILD)
	QVBoxLayout *_layout = nullptr;
#endif
};

// Reads a descriptor emitted by the Python SDK and builds the matching widget
// into the currently active settings box, persisting edits through
// Spark::Storage::setPluginSetting. A container object with a "settings" (or
// "descriptors") array applies every entry in order; a bare descriptor applies
// just that one widget.
void applyPluginSettingDescriptor(const QJsonObject &descriptor);
void ShowPluginManager(QWidget *parent);

} // namespace Ui
} // namespace Spark
