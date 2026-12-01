/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "VGMFileView.h"

#include "hexview/HexView.h"
#include "SnappingSplitter.h"
#include "VGMFileTreeView.h"
#include "workarea/SourceInspectorPresentation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <utility>

#include <QFocusEvent>
#include <QFontMetricsF>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

namespace {

int boundedInt(u64 value) {
  return static_cast<int>(std::min<u64>(value, std::numeric_limits<int>::max()));
}

}  // namespace

VGMFileView::VGMFileView(std::shared_ptr<const vgmtrans::core::SourceInspection> inspection,
                         const vgmtrans::core::Asset& asset, QWidget* parent)
    : QWidget(parent), inspection_(std::move(inspection)) {
  Q_ASSERT(inspection_);
  setWindowTitle(QString::fromStdString(inspection_->metadata().name));
  setAttribute(Qt::WA_DeleteOnClose);
  setCursor(Qt::ArrowCursor);

  splitter_ = new SnappingSplitter(Qt::Horizontal, this);
  hexView_ = new HexView(inspection_, splitter_);
  treeView_ = new VGMFileTreeView(inspection_, asset, splitter_);

  hexView_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  splitter_->addWidget(hexView_);
  splitter_->addWidget(treeView_);
  splitter_->setSizes(QList<int>{hexView_->getViewportFullWidth(), treeViewMinimumWidth});
  splitter_->setStretchFactor(0, 0);
  splitter_->setStretchFactor(1, 1);
  splitter_->persistState();
  resetSnapRanges();
  hexView_->setMaximumWidth(hexView_->getViewportFullWidth());
  treeView_->setMinimumWidth(treeViewMinimumWidth);
  defaultHexFont_ = hexView_->font();

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  layout->addWidget(splitter_);

  connect(hexView_, &HexView::selectionChanged, this, &VGMFileView::onSelectionChange);
  connect(hexView_, &HexView::seekToEventRequested, this, &VGMFileView::seekToAnnotation);
  connect(hexView_, &HexView::notePreviewRequested, this, &VGMFileView::notePreviewRequested);
  connect(hexView_, &HexView::notePreviewStopped, this, &VGMFileView::notePreviewStopped);
  connect(treeView_, &VGMFileTreeView::seekToAnnotationRequested, this, &VGMFileView::seekToAnnotation);
  connect(treeView_, &VGMFileTreeView::statusItemChanged, this, &VGMFileView::updateStatus);
  connect(treeView_, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem* item, QTreeWidgetItem*) {
            const auto sourceItem = treeView_->sourceItemForItem(item);
            if (sourceItem.valid()) {
              onSelectionChange(sourceItem);
            } else {
              hexView_->setSelectedRange(treeView_->rangeForItem(item));
            }
          });

  connect(new QShortcut(QKeySequence::ZoomIn, this), &QShortcut::activated, this, &VGMFileView::increaseHexViewFont);
  connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Equal), this), &QShortcut::activated, this,
          &VGMFileView::increaseHexViewFont);
  connect(new QShortcut(QKeySequence::ZoomOut, this), &QShortcut::activated, this, &VGMFileView::decreaseHexViewFont);
  connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_0), this), &QShortcut::activated, this,
          &VGMFileView::resetHexViewFont);
}

void VGMFileView::focusInEvent(QFocusEvent* event) {
  QWidget::focusInEvent(event);
  treeView_->updateStatusBar();
}

void VGMFileView::resetSnapRanges() const {
  splitter_->clearSnapRanges();
  for (const auto range : hexView_->splitterSnapRanges()) {
    splitter_->addSnapRange(0, range.lowerBound, range.upperBound);
  }
}

void VGMFileView::updateHexViewFont(qreal sizeIncrement) const {
  QFont font = hexView_->font();
  QFontMetricsF metrics(font);
  const qreal originalWidth = metrics.horizontalAdvance("A");
  qreal fontSize = font.pointSizeF();
  for (int index = 0; index < 3; ++index) {
    fontSize += sizeIncrement;
    font.setPointSizeF(fontSize);
    metrics = QFontMetricsF(font);
    if (!qFuzzyCompare(metrics.horizontalAdvance("A"), originalWidth)) {
      break;
    }
  }
  applyHexViewFont(font);
}

void VGMFileView::applyHexViewFont(QFont font) const {
  const QList<int> splitterSizes = splitter_->sizes();
  const int actualWidthBeforeResize =
      splitterSizes.isEmpty() ? hexView_->getViewportFullWidth() : splitterSizes.first();
  const int fullWidthBeforeResize = std::max(1, hexView_->getViewportFullWidth());

  hexView_->setFont(font);
  hexView_->setMaximumWidth(hexView_->getViewportFullWidth());

  const float percentVisible = static_cast<float>(actualWidthBeforeResize) / static_cast<float>(fullWidthBeforeResize);
  const int fullWidthAfterResize = std::max(1, hexView_->getViewportFullWidth());
  const int widthChange = fullWidthAfterResize - fullWidthBeforeResize;
  const int scaledWidthChange = static_cast<int>(std::round(static_cast<float>(widthChange) * percentVisible));
  const int newWidth = std::max(1, actualWidthBeforeResize + scaledWidthChange);
  resetSnapRanges();
  splitter_->setSizes(QList<int>{newWidth, treeViewMinimumWidth});
  splitter_->persistState();
}

void VGMFileView::resetHexViewFont() {
  applyHexViewFont(defaultHexFont_);
}

void VGMFileView::increaseHexViewFont() {
  updateHexViewFont(+0.5);
}

void VGMFileView::decreaseHexViewFont() {
  updateHexViewFont(-0.5);
}

void VGMFileView::onSelectionChange(vgmtrans::core::SourceInspectionItem item) {
  hexView_->setSelectedItem(item);
  const QSignalBlocker blocker(treeView_);
  if (treeView_->sourceItemForItem(treeView_->currentItem()) != item) {
    treeView_->setSelectedItem(item);
  }
  updateStatus(item);
}

void VGMFileView::seekToAnnotation(vgmtrans::core::SourceAnnotationId annotation) {
  if (!annotation.valid()) {
    return;
  }
  emit seekToAnnotationRequested(annotation);
  if (playbackTimeline_) {
    if (const auto tick = playbackTimeline_->firstTickFor(annotation)) {
      emit playbackSeekRequested(boundedInt(*tick), PositionChangeOrigin::HexView);
    }
  }
}

void VGMFileView::setSeekModifierActive(bool active) {
  hexView_->setSeekModifierActive(active);
}

void VGMFileView::setPlaybackAnnotations(const std::vector<vgmtrans::core::SourceAnnotationId>& annotations,
                                         const std::vector<QColor>& colors) {
  hexView_->setPlaybackActive(!annotations.empty());
  hexView_->setPlaybackSelectionsForAnnotations(annotations, colors);
  treeView_->setPlaybackAnnotations(annotations);
}

void VGMFileView::setPlaybackTimeline(std::shared_ptr<const vgmtrans::core::PlaybackTimeline> timeline) {
  playbackTimeline_ = std::move(timeline);
  lastPlaybackAnnotations_.clear();
  lastPlaybackColors_.clear();
  lastPlaybackPosition_ = 0;
  clearPlaybackAnnotations(false);
}

void VGMFileView::onPlaybackPositionChanged(int current, PositionChangeOrigin origin) {
  if (!isVisible() || !playbackTimeline_) {
    return;
  }

  const auto delta = static_cast<s64>(current) - lastPlaybackPosition_;
  const bool shortAdvance = origin == PositionChangeOrigin::Playback && delta >= 0 && delta <= 20;
  const bool shortSeek = origin == PositionChangeOrigin::SeekBar && delta >= -500 && delta <= 500;
  const int from = shortAdvance || shortSeek ? lastPlaybackPosition_ : current;
  lastPlaybackPosition_ = current;
  if (shortSeek) {
    // Show passed-through events for one frame, then fade all but the destination.
    QTimer::singleShot(0, this, [this, current, timeline = playbackTimeline_] {
      if (playbackTimeline_ == timeline && lastPlaybackPosition_ == current) {
        onPlaybackPositionChanged(current, PositionChangeOrigin::HexView);
      }
    });
  }

  std::vector<vgmtrans::core::SourceAnnotationId> annotations;
  std::vector<QColor> colors;
  std::unordered_set<u32> seen;
  for (const auto& span : playbackTimeline_->overlapping(std::max(0, from), std::max(0, current))) {
    if (!span.annotation.valid() || !seen.insert(span.annotation.value).second) {
      continue;
    }
    annotations.push_back(span.annotation);
    const u32 colorIndex = span.channel.value_or(playbackTrackIndex(span.annotation));
    colors.push_back(QColor::fromHsv(static_cast<int>((colorIndex * 43) % 360), 190, 235));
  }

  if (annotations == lastPlaybackAnnotations_ && colors == lastPlaybackColors_) {
    hexView_->requestPlaybackFrame();
    return;
  }
  lastPlaybackAnnotations_ = annotations;
  lastPlaybackColors_ = colors;
  setPlaybackAnnotations(annotations, colors);
}

void VGMFileView::clearPlaybackAnnotations(bool fade) {
  hexView_->clearPlaybackSelections(fade);
  hexView_->setPlaybackActive(false);
  treeView_->setPlaybackAnnotations({});
}

void VGMFileView::refreshStatus() {
  treeView_->updateStatusBar();
}

u32 VGMFileView::playbackTrackIndex(
    vgmtrans::core::SourceAnnotationId annotationId) const {
  while (annotationId.valid()) {
    const auto* annotation = inspection_->annotation(annotationId);
    if (annotation == nullptr) {
      break;
    }
    if (annotation->owner &&
        annotation->owner->kind == vgmtrans::core::ObjectKind::SequenceTrack) {
      return annotation->owner->index0;
    }
    annotationId = annotation->parent.value_or(vgmtrans::core::SourceAnnotationId{});
  }
  return 0;
}

void VGMFileView::updateStatus(vgmtrans::core::SourceInspectionItem item) {
  const auto* annotation = inspection_->annotation(item);
  if (annotation == nullptr) {
    emit statusChanged({}, {}, {}, -1, -1);
    return;
  }
  if (const auto* field = inspection_->field(item)) {
    const auto range = inspection_->range(item);
    emit statusChanged(
        QStringLiteral("<b>%1</b>").arg(SourceInspectorPresentation::fieldLabel(*field)),
        CapsuleText{.prefix = SourceInspectorPresentation::fieldValue(*field)},
        SourceInspectorPresentation::fieldIcon(), boundedInt(range.offset), boundedInt(range.size));
    return;
  }
  emit statusChanged(QStringLiteral("<b>%1</b>").arg(QString::fromStdString(annotation->label)),
                     SourceInspectorPresentation::description(*annotation),
                     SourceInspectorPresentation::icon(*annotation), boundedInt(annotation->range.offset),
                     boundedInt(annotation->range.size));
}
