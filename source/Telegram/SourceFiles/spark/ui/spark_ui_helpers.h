#pragma once

#if defined(SPARK_DESKTOP_BUILD)
#include "styles/style_widgets.h"
#include "ui/style/style_core.h"

namespace Spark::Ui {

// Unified Discord-grade rounded InputField style for Spark modals and settings dialogs:
// soft MutedSurfaceBg fill, 10px corner radius, 1px hairline border shifting to Accent on focus,
// clean inline placeholder, and balanced inner padding (eliminates flat black underlined pits).
[[nodiscard]] inline const style::InputField &RoundedInputFieldStyle() {
	static style::InputField st = st::defaultInputField;
	static bool initialized = false;
	if (!initialized) {
		initialized = true;
		st.textBg = st::filterInputInactiveBg;
		st.textBgActive = st::filterInputActiveBg;
		st.textFg = st::windowFg;
		st.textMargins = style::margins(
			style::ConvertScale(12),
			style::ConvertScale(9),
			style::ConvertScale(12),
			style::ConvertScale(9));
		st.placeholderFg = st::windowSubTextFg;
		st.placeholderFgActive = st::windowSubTextFg;
		st.placeholderMargins = style::margins(0, 0, 0, 0);
		st.placeholderScale = 0.;
		st.placeholderShift = 0;
		st.placeholderFont = st::normalFont;
		st.border = style::ConvertScale(1);
		st.borderActive = style::ConvertScale(2);
		st.borderRadius = style::ConvertScale(10);
		st.borderDenominator = 1;
		st.borderFg = st::inputBorderFg;
		st.borderFgActive = st::windowBgActive;
		st.heightMin = style::ConvertScale(38);
	}
	return st;
}

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
