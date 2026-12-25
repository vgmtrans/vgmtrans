/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#pragma once

#include "value/export/ExportTypes.h"

#include <QStringList>

#include <span>

namespace vgmtrans::ui {

inline QStringList diagnosticMessages(std::span<const core::Diagnostic> diagnostics, const QString& fallback = {}) {
  QStringList messages;
  for (const auto& diagnostic : diagnostics) {
    if (!diagnostic.message.empty()) {
      messages << QString::fromStdString(diagnostic.message);
    }
  }
  if (messages.isEmpty() && !fallback.isEmpty()) {
    messages << fallback;
  }
  return messages;
}

inline QStringList exportMessages(const core::Artifact& artifact, const QString& failureMessage = {}) {
  return diagnosticMessages(artifact.diagnostics, artifact.bytes.empty() ? failureMessage : QString{});
}

}  // namespace vgmtrans::ui
