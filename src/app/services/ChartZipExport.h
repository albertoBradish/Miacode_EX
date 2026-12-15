#pragma once

#include "media_tools/zip_export/ChartZipPackager.h"
#include <QVariantMap>

class QDateTime;
class SimaiDocument;

namespace miacode::library {
zip_export::ChartZipResult exportChartZip(zip_export::ChartZipInput input, const QVariantMap& options,
    const zip_export::ChartZipProgressFn& progress = {});
QString handOrderArchiveStem(const SimaiDocument& document, int difficultyId);
zip_export::ChartZipResult exportHandOrderZip(SimaiDocument document, int difficultyId,
    const QString& chartPath, const QString& outputZipPath, const QString& designer,
    const QDateTime& localTime, const zip_export::ChartZipProgressFn& progress = {});
}
