/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Math.h>
#include <LibGfx/Bitmap.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/PrintPreviewDialog.h>
#include <UI/Qt/RemoteView.h>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace Ladybird {

// The space around and between the pages of the preview, in logical pixels.
static constexpr int PAGE_SPACING = 16;

static constexpr double CSS_PIXELS_PER_INCH = 96;
static constexpr double CSS_PIXELS_PER_MILLIMETER = CSS_PIXELS_PER_INCH / 25.4;

struct PaperSize {
    char const* name;
    double width;
    double height;
};

static constexpr PaperSize PAPER_SIZES[] = {
    { "Letter", 8.5 * CSS_PIXELS_PER_INCH, 11 * CSS_PIXELS_PER_INCH },
    { "Legal", 8.5 * CSS_PIXELS_PER_INCH, 14 * CSS_PIXELS_PER_INCH },
    { "Tabloid", 11 * CSS_PIXELS_PER_INCH, 17 * CSS_PIXELS_PER_INCH },
    { "A3", 297 * CSS_PIXELS_PER_MILLIMETER, 420 * CSS_PIXELS_PER_MILLIMETER },
    { "A4", 210 * CSS_PIXELS_PER_MILLIMETER, 297 * CSS_PIXELS_PER_MILLIMETER },
    { "A5", 148 * CSS_PIXELS_PER_MILLIMETER, 210 * CSS_PIXELS_PER_MILLIMETER },
};

struct Margins {
    char const* name;
    double size;
};

static constexpr Margins MARGINS[] = {
    { "Default", 0.5 * CSS_PIXELS_PER_INCH },
    { "None", 0 },
    { "Narrow", 0.25 * CSS_PIXELS_PER_INCH },
    { "Wide", 1 * CSS_PIXELS_PER_INCH },
};

// A page of the preview, drawn white until its raster comes.
class PrintPreviewDialog::PageWidget final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    PageWidget(QWidget* parent, Gfx::FloatSize page_size)
        : QWidget(parent)
        , m_page_size(page_size)
    {
    }

    Gfx::FloatSize page_size() const { return m_page_size; }

    // The device pixels per CSS pixel of the page that a raster as wide as the widget has, so that it is shown as it
    // was drawn.
    double pixels_per_css_pixel(qreal device_pixel_ratio) const { return width() * device_pixel_ratio / m_page_size.width(); }

    // The width of the raster of the page at the scale given, in device pixels.
    static int raster_width(Gfx::FloatSize page_size, double pixels_per_css_pixel)
    {
        return round_to<int>(page_size.width() * pixels_per_css_pixel);
    }

    // Whether a raster of the page at the scale given is to be asked for: it is neither shown nor asked for already.
    bool needs_raster(double pixels_per_css_pixel) const
    {
        auto width = raster_width(m_page_size, pixels_per_css_pixel);
        if (m_raster && m_raster->width() == width)
            return false;
        return m_requested_raster_width != width;
    }

    void did_request_raster(double pixels_per_css_pixel) { m_requested_raster_width = raster_width(m_page_size, pixels_per_css_pixel); }

    void did_receive_raster(RefPtr<Gfx::Bitmap const> raster)
    {
        // NB: A raster that was asked for at another scale while this one was in flight is still on its way.
        if (!raster || raster->width() == m_requested_raster_width)
            m_requested_raster_width = {};
        if (!raster)
            return;
        m_raster = AK::move(raster);
        m_image = image_borrowing_bitmap(*m_raster);
        update();
    }

protected:
    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        auto page_rect = rect();
        painter.fillRect(page_rect, Qt::white);
        if (!m_image.isNull()) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(page_rect, m_image);
        }
        painter.setPen(QColor(0, 0, 0, 64));
        painter.drawRect(page_rect.adjusted(0, 0, -1, -1));
    }

private:
    Gfx::FloatSize m_page_size;
    RefPtr<Gfx::Bitmap const> m_raster;
    QImage m_image;
    Optional<int> m_requested_raster_width;
};

PrintPreviewDialog::PrintPreviewDialog(QWidget* parent, RemoteView& view)
    : QDialog(parent)
    , m_view(view.make_weak_ptr<RemoteView>())
{
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("LadybirdPrintPreviewDialog");
    setWindowTitle("Print");
    setWindowModality(Qt::WindowModal);
    resize(960, 720);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_scroll_area = new QScrollArea(this);
    m_scroll_area->setWidgetResizable(true);
    m_scroll_area->setFrameShape(QFrame::NoFrame);
    m_scroll_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll_area->setBackgroundRole(QPalette::Dark);
    m_scroll_area->viewport()->installEventFilter(this);
    m_pages_container = new QWidget;
    m_pages_container->setBackgroundRole(QPalette::Dark);
    m_pages_layout = new QVBoxLayout(m_pages_container);
    m_pages_layout->setContentsMargins(PAGE_SPACING, PAGE_SPACING, PAGE_SPACING, PAGE_SPACING);
    m_pages_layout->setSpacing(PAGE_SPACING);
    m_pages_layout->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_scroll_area->setWidget(m_pages_container);
    layout->addWidget(m_scroll_area, 1);

    auto* panel = new QWidget(this);
    panel->setMinimumWidth(280);
    auto* panel_layout = new QVBoxLayout(panel);
    panel_layout->setContentsMargins(20, 18, 20, 18);
    panel_layout->setSpacing(12);

    m_page_count_label = new QLabel(panel);
    panel_layout->addWidget(m_page_count_label);

    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(12);

    m_paper_combo = new QComboBox(panel);
    for (auto const& paper : PAPER_SIZES)
        m_paper_combo->addItem(paper.name);
    // NB: Paper in the US is measured in inches, and elsewhere in millimeters.
    m_paper_combo->setCurrentText(QLocale().measurementSystem() == QLocale::ImperialUSSystem ? "Letter" : "A4");
    form->addRow("Paper", m_paper_combo);

    m_orientation_combo = new QComboBox(panel);
    m_orientation_combo->addItem("Portrait");
    m_orientation_combo->addItem("Landscape");
    form->addRow("Orientation", m_orientation_combo);

    m_margins_combo = new QComboBox(panel);
    for (auto const& margins : MARGINS)
        m_margins_combo->addItem(margins.name);
    form->addRow("Margins", m_margins_combo);

    panel_layout->addLayout(form);
    panel_layout->addStretch(1);

    auto* buttons = new QDialogButtonBox(panel);
    m_print_button = buttons->addButton("Print", QDialogButtonBox::AcceptRole);
    // FIXME: Send the pages to printers.
    m_print_button->setEnabled(false);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    panel_layout->addWidget(buttons);
    layout->addWidget(panel);

    m_page_request_timer = new QTimer(this);
    m_page_request_timer->setSingleShot(true);
    m_page_request_timer->setInterval(0);
    connect(m_page_request_timer, &QTimer::timeout, this, [this] { request_visible_pages(); });
    connect(m_scroll_area->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { schedule_page_requests(); });

    for (auto* combo : { m_paper_combo, m_orientation_combo, m_margins_combo })
        connect(combo, &QComboBox::currentIndexChanged, this, [this] { update_settings(); });
    connect(this, &QDialog::finished, this, [this] { end_print_session(); });

    view.on_print_session_update = [this](u64 generation, auto const& page_sizes) {
        did_update(generation, page_sizes);
    };
    view.on_printed_page_render = [this](u64 generation, size_t page_index, RefPtr<Gfx::Bitmap const> raster) {
        did_render(generation, page_index, AK::move(raster));
    };

    update_settings();
}

PrintPreviewDialog::~PrintPreviewDialog()
{
    end_print_session();
}

Web::PrintSettings PrintPreviewDialog::settings() const
{
    auto const& paper = PAPER_SIZES[max(m_paper_combo->currentIndex(), 0)];
    auto margin = MARGINS[max(m_margins_combo->currentIndex(), 0)].size;
    auto is_landscape = m_orientation_combo->currentIndex() == 1;
    return {
        .paper_width = is_landscape ? paper.height : paper.width,
        .paper_height = is_landscape ? paper.width : paper.height,
        .margin_top = margin,
        .margin_right = margin,
        .margin_bottom = margin,
        .margin_left = margin,
    };
}

void PrintPreviewDialog::update_settings()
{
    if (!m_view)
        return;
    m_view->update_print_session(++m_generation, settings());
    m_page_count_label->setText("Laying out pages…");
}

void PrintPreviewDialog::did_update(u64 generation, Vector<Gfx::FloatSize> const& page_sizes)
{
    // NB: The pages of settings that the user has changed again since are of no use.
    if (generation != m_generation)
        return;

    for (auto* page_widget : m_page_widgets)
        delete page_widget;
    m_page_widgets.clear();
    m_page_sizes = page_sizes;

    for (auto page_size : m_page_sizes) {
        auto* page_widget = new PageWidget(m_pages_container, page_size);
        m_pages_layout->addWidget(page_widget, 0, Qt::AlignHCenter);
        m_page_widgets.append(page_widget);
    }

    if (m_page_sizes.is_empty())
        m_page_count_label->setText("Nothing to print");
    else
        m_page_count_label->setText(QString("%1 %2").arg(m_page_sizes.size()).arg(m_page_sizes.size() == 1 ? "page" : "pages"));
    m_scroll_area->verticalScrollBar()->setValue(0);
    lay_out_pages();
}

void PrintPreviewDialog::did_render(u64 generation, size_t page_index, RefPtr<Gfx::Bitmap const> raster)
{
    if (generation != m_generation || page_index >= m_page_widgets.size())
        return;
    m_page_widgets[page_index]->did_receive_raster(AK::move(raster));
    // NB: Pages that came into view while this one was drawn are asked for now.
    schedule_page_requests();
}

double PrintPreviewDialog::preview_scale() const
{
    double widest_page = 0;
    for (auto page_size : m_page_sizes)
        widest_page = max(widest_page, static_cast<double>(page_size.width()));
    if (widest_page <= 0)
        return 1;
    auto available_width = static_cast<double>(m_scroll_area->viewport()->width() - 2 * PAGE_SPACING);
    return clamp(available_width / widest_page, 0.1, 1.0);
}

void PrintPreviewDialog::lay_out_pages()
{
    auto scale = preview_scale();
    for (auto* page_widget : m_page_widgets) {
        auto size = page_widget->page_size();
        page_widget->setFixedSize(AK::round(size.width() * scale), AK::round(size.height() * scale));
    }
    schedule_page_requests();
}

void PrintPreviewDialog::schedule_page_requests()
{
    m_page_request_timer->start();
}

void PrintPreviewDialog::request_visible_pages()
{
    if (!m_view)
        return;
    // NB: The pages are where the layout puts them only once it has run.
    m_pages_layout->activate();

    // NB: The pages just out of view are drawn too, so that they are ready as the user scrolls to them.
    auto viewport = m_scroll_area->viewport();
    auto visible_rect = QRect { m_pages_container->mapFrom(viewport, QPoint {}), viewport->size() };
    visible_rect.adjust(0, -viewport->height(), 0, viewport->height());

    for (size_t index = 0; index < m_page_widgets.size(); ++index) {
        auto* page_widget = m_page_widgets[index];
        auto pixels_per_css_pixel = page_widget->pixels_per_css_pixel(devicePixelRatioF());
        if (!page_widget->geometry().intersects(visible_rect) || !page_widget->needs_raster(pixels_per_css_pixel))
            continue;
        page_widget->did_request_raster(pixels_per_css_pixel);
        m_view->render_printed_page(m_generation, index, pixels_per_css_pixel);
    }
}

void PrintPreviewDialog::end_print_session()
{
    auto view = AK::move(m_view);
    if (!view)
        return;
    view->on_print_session_update = nullptr;
    view->on_printed_page_render = nullptr;
    view->end_print_session();
}

bool PrintPreviewDialog::eventFilter(QObject* object, QEvent* event)
{
    if (object == m_scroll_area->viewport() && event->type() == QEvent::Resize)
        lay_out_pages();
    return QDialog::eventFilter(object, event);
}

}
