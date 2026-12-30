#include "graphics_panel.h"
#include "comal_scene_model.h"

#include <QVBoxLayout>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QGraphicsEllipseItem>
#include <QGraphicsPixmapItem>
#include <QResizeEvent>
#include <QMouseEvent>
#include <QtMath>
#include <QGraphicsTextItem>
#include <QMenu>
#include <QAction>
#include <QFileDialog>
#include <QPen>
#include <QBrush>
#include <QImage>
#include <QPainter>
#include <QSvgGenerator>

using namespace comal::graphics;

static QColor toQt(const Color& c) {
    return QColor(c.r, c.g, c.b, c.a);
}

GraphicsPanel::GraphicsPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    scene_ = new QGraphicsScene(0, 0, 640, 480, this);
    view_  = new QGraphicsView(scene_, this);
    view_->setRenderHint(QPainter::Antialiasing);
    layout->addWidget(view_);

    // The mouse over a picture from showFrame() is reported (GSX locator).
    view_->viewport()->setMouseTracking(true);
    view_->viewport()->installEventFilter(this);
    // Clicking the picture must not take the keyboard from the console terminal,
    // where a running program reads its keys.
    view_->setFocusPolicy(Qt::NoFocus);

    // Context menu on the graphics view
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(view_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QMenu menu(this);
        menu.addAction(tr("Clear"), this, [this]() { emit clearRequested(); });
        menu.addSeparator();
        menu.addAction(tr("Save as PNG..."), this, &GraphicsPanel::saveAsPng);
        menu.addAction(tr("Save as SVG..."), this, &GraphicsPanel::saveAsSvg);
        menu.exec(view_->mapToGlobal(pos));
    });

    scene_->setBackgroundBrush(QColor(240, 240, 255));

    // Placeholder label
    auto *label = scene_->addText("Graphics Canvas\n(DRAW output goes here)");
    label->setPos(150, 200);
    label->setDefaultTextColor(Qt::gray);
}

void GraphicsPanel::showFrame(const QImage &frame)
{
    const QPixmap pixmap = QPixmap::fromImage(frame);
    if (!frameItem_) {
        scene_->clear();
        scene_->setBackgroundBrush(Qt::black);
        frameItem_ = scene_->addPixmap(pixmap);
        frameItem_->setTransformationMode(Qt::FastTransformation);   // sharp pixels
        view_->viewport()->setCursor(Qt::CrossCursor);
        scene_->setSceneRect(pixmap.rect());
    } else {
        frameItem_->setPixmap(pixmap);
    }
    view_->fitInView(frameItem_, Qt::KeepAspectRatio);
}

bool GraphicsPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != view_->viewport() || !frameItem_)
        return QWidget::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseMove:
    case QEvent::MouseButtonPress: {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPointF scenePos = view_->mapToScene(mouse->position().toPoint());
        const QPoint pixel(qFloor(scenePos.x()), qFloor(scenePos.y()));
        const bool over = frameItem_->pixmap().rect().contains(pixel);
        int button = 0;
        if (event->type() == QEvent::MouseButtonPress)
            button = mouse->button() == Qt::LeftButton ? 1 : mouse->button() == Qt::RightButton ? 2 : 0;
        emit pointerChanged(over, pixel, button);
        // A right click is the program's: no context menu over a picture.
        return button == 2;
    }
    case QEvent::ContextMenu:
        return true;   // the right button belongs to the program
    case QEvent::Leave:
        emit pointerChanged(false, QPoint(), 0);
        break;
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void GraphicsPanel::endFrame()
{
    if (!frameItem_)
        return;
    frameItem_ = nullptr;   // scene_->clear() deletes it
    view_->viewport()->unsetCursor();
    view_->resetTransform();
    scene_->setSceneRect(0, 0, 640, 480);
}

void GraphicsPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (frameItem_)
        view_->fitInView(frameItem_, Qt::KeepAspectRatio);
}

void GraphicsPanel::clearCanvas()
{
    endFrame();
    scene_->clear();
    scene_->setBackgroundBrush(QColor(240, 240, 255));
}

void GraphicsPanel::saveAsPng()
{
    QString path = QFileDialog::getSaveFileName(
        this, tr("Save as PNG"), QString(), tr("PNG Images (*.png)"));
    if (path.isEmpty()) return;

    QRectF sceneRect = scene_->sceneRect();
    QImage image(sceneRect.size().toSize(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    scene_->render(&painter);
    painter.end();

    image.save(path);
}

void GraphicsPanel::saveAsSvg()
{
    QString path = QFileDialog::getSaveFileName(
        this, tr("Save as SVG"), QString(), tr("SVG Files (*.svg)"));
    if (path.isEmpty()) return;

    QRectF sceneRect = scene_->sceneRect();
    QSvgGenerator svg;
    svg.setFileName(path);
    svg.setSize(sceneRect.size().toSize());
    svg.setViewBox(QRect(QPoint(0, 0), sceneRect.size().toSize()));
    svg.setTitle(tr("OpenCOMAL Graphics"));

    QPainter painter(&svg);
    painter.setRenderHint(QPainter::Antialiasing);
    scene_->render(&painter);
    painter.end();
}

void GraphicsPanel::renderScene(const comal::graphics::Scene& model)
{
    // Acquire the scene lock to safely read the scene during rendering.
    // This prevents data races when the interpreter thread modifies the scene
    // via DRAW commands while the GUI thread is rendering.
    auto lock = model.acquireLock();

    endFrame();
    scene_->clear();
    scene_->setBackgroundBrush(toQt(model.backgroundColor));
    renderGroup(model.root(), model, 0, 0);
}

void GraphicsPanel::renderGroup(const Group& group,
                                const comal::graphics::Scene& model,
                                double offsetX, double offsetY)
{
    double gx = offsetX + group.x;
    double gy = offsetY + group.y;

    for (const auto& shape : group.shapes) {
        QPen pen(Qt::NoPen);
        if (shape.hasStroke) {
            pen = QPen(toQt(shape.strokeColor), shape.lineWidth);
        }

        QBrush brush(Qt::NoBrush);
        if (shape.hasFill) {
            brush = QBrush(toQt(shape.fillColor));
        }

        if (auto* line = std::get_if<LineShape>(&shape.data)) {
            scene_->addLine(gx + line->x1, gy + line->y1,
                           gx + line->x2, gy + line->y2, pen);
        }
        else if (auto* rect = std::get_if<RectShape>(&shape.data)) {
            scene_->addRect(gx + rect->x, gy + rect->y,
                           rect->w, rect->h, pen, brush);
        }
        else if (auto* circ = std::get_if<CircleShape>(&shape.data)) {
            double d = circ->r * 2;
            scene_->addEllipse(gx + circ->cx - circ->r,
                              gy + circ->cy - circ->r,
                              d, d, pen, brush);
        }
        else if (auto* ell = std::get_if<EllipseShape>(&shape.data)) {
            scene_->addEllipse(gx + ell->x, gy + ell->y,
                              ell->w, ell->h, pen, brush);
        }
        else if (auto* px = std::get_if<PixelShape>(&shape.data)) {
            scene_->addRect(gx + px->x, gy + px->y,
                           1.0, 1.0,
                           QPen(Qt::NoPen), QBrush(toQt(px->color)));
        }
        else if (auto* txt = std::get_if<TextShape>(&shape.data)) {
            QFont font;
            font.setPointSizeF(txt->fontSize);
            auto* item = scene_->addText(QString::fromStdString(txt->text), font);
            item->setPos(gx + txt->x, gy + txt->y);
            // Use stroke color as text color; fall back to black if stroke disabled
            QColor textColor = shape.hasStroke
                ? toQt(shape.strokeColor)
                : QColor(0, 0, 0, 255);
            item->setDefaultTextColor(textColor);
        }
    }

    // Recurse into child groups
    for (const auto& child : group.children) {
        renderGroup(*child, model, gx, gy);
    }
}
