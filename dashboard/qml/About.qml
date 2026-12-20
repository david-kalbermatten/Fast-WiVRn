import QtQuick
import org.kde.coreaddons as KCoreAddons
import org.kde.kirigamiaddons.formcard as FormCard

FormCard.AboutPage {
	aboutData: KCoreAddons.AboutData
	donateUrl: "https://opencollective.com/wivrn"
	getInvolvedUrl: ""
	background: TransparentPageBackground {}
}
