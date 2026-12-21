/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Math.h>
#include <LibCore/AnonymousBuffer.h>
#include <LibGfx/Bitmap.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/PrintPreviewDialog.h>
#include <UI/Qt/RemoteView.h>
#include <UI/Qt/StringUtils.h>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#ifdef LADYBIRD_HAS_PRINTERS
#    include <QPrintDialog>
#    include <QPrinter>
#    include <QPrinterInfo>
#    include <QTemporaryFile>
#    include <cups/cups.h>
#endif

namespace Ladybird {

// The space around and between the pages of the preview, in logical pixels.
static constexpr int PAGE_SPACING = 16;

static constexpr double CSS_PIXELS_PER_INCH = 96;
static constexpr double CSS_PIXELS_PER_MILLIMETER = CSS_PIXELS_PER_INCH / 25.4;

struct PaperSize {
    char const* name;
    double width;
    double height;
    QPageSize::PageSizeId page_size_id;
    // The name of the paper that printers know it by, from PWG 5101.1.
    char const* media;
};

static constexpr PaperSize PAPER_SIZES[] = {
    { "Letter", 8.5 * CSS_PIXELS_PER_INCH, 11 * CSS_PIXELS_PER_INCH, QPageSize::Letter, "na_letter_8.5x11in" },
    { "Legal", 8.5 * CSS_PIXELS_PER_INCH, 14 * CSS_PIXELS_PER_INCH, QPageSize::Legal, "na_legal_8.5x14in" },
    { "Tabloid", 11 * CSS_PIXELS_PER_INCH, 17 * CSS_PIXELS_PER_INCH, QPageSize::Tabloid, "na_ledger_11x17in" },
    { "A3", 297 * CSS_PIXELS_PER_MILLIMETER, 420 * CSS_PIXELS_PER_MILLIMETER, QPageSize::A3, "iso_a3_297x420mm" },
    { "A4", 210 * CSS_PIXELS_PER_MILLIMETER, 297 * CSS_PIXELS_PER_MILLIMETER, QPageSize::A4, "iso_a4_210x297mm" },
    { "A5", 148 * CSS_PIXELS_PER_MILLIMETER, 210 * CSS_PIXELS_PER_MILLIMETER, QPageSize::A5, "iso_a5_148x210mm" },
};

static constexpr int MAXIMUM_COPIES = 999;

// A name to save the pages of a document as, from its title, with no characters that file systems refuse.
static QString pdf_file_name_for_title(QString title)
{
    static constexpr QStringView forbidden_characters = u"/\\:*?\"<>|";
    for (auto& character : title) {
        if (character.unicode() < 0x20 || forbidden_characters.contains(character))
            character = u'_';
    }
    title = title.trimmed();
    if (title.isEmpty())
        title = "Untitled";
    return title + ".pdf";
}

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
        if (m_image.width() == width)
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
        m_image = image_from_bitmap(*raster);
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

    auto* form = m_form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(12);

    // NB: A printer is listed and known by its queue name, which is also the data of its item; its description, if it
    //     has one, is the item's tooltip. Saving as a PDF document has no name.
    m_destination_combo = new QComboBox(panel);
#ifdef LADYBIRD_HAS_PRINTERS
    for (auto const& name : QPrinterInfo::availablePrinterNames()) {
        m_destination_combo->addItem(name, name);
        if (auto description = QPrinterInfo::printerInfo(name).description(); !description.isEmpty())
            m_destination_combo->setItemData(m_destination_combo->count() - 1, description, Qt::ToolTipRole);
    }
#endif
    m_destination_combo->addItem("Save as PDF");
    if (auto index = m_destination_combo->findData(default_printer_name()); index >= 0)
        m_destination_combo->setCurrentIndex(index);
    else
        m_destination_combo->setCurrentIndex(m_destination_combo->count() - 1);
    form->addRow("Destination", m_destination_combo);

    m_printer_properties_button = new QPushButton("Printer properties…", panel);
    form->addRow(QString {}, m_printer_properties_button);

    m_pages_edit = new QLineEdit(panel);
    m_pages_edit->setPlaceholderText("All");
    m_pages_edit->setToolTip("The pages to print, such as 1-3, 5");
    form->addRow("Pages", m_pages_edit);

    m_copies_spin_box = new QSpinBox(panel);
    m_copies_spin_box->setRange(1, MAXIMUM_COPIES);
    form->addRow("Copies", m_copies_spin_box);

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
    m_print_button->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { print(); });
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
    connect(m_destination_combo, &QComboBox::currentIndexChanged, this, [this] { update_destination(); });
    connect(m_printer_properties_button, &QPushButton::clicked, this, [this] { show_printer_properties(); });
    connect(m_pages_edit, &QLineEdit::textChanged, this, [this] { update_print_button(); });
    connect(this, &QDialog::finished, this, [this] { end_print_session(); });

    view.on_print_session_update = [this](u64 generation, auto const& page_sizes) {
        did_update(generation, page_sizes);
    };
    view.on_printed_page_render = [this](u64 generation, size_t page_index, RefPtr<Gfx::Bitmap const> raster) {
        did_render(generation, page_index, AK::move(raster));
    };
    view.on_print_session_pdf = [this](u64 generation, Optional<Core::AnonymousBuffer> const& pdf) {
        did_print_to_pdf(generation, pdf);
    };

    m_job_title = qstring_from_utf16_string(view.title());
    update_destination();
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
    m_pages_are_current = false;
    m_page_count_label->setText("Laying out pages…");
    update_print_button();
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
    m_pages_are_current = true;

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
    update_print_button();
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
    view->on_print_session_pdf = nullptr;
    view->end_print_session();
}

QString PrintPreviewDialog::default_printer_name()
{
#ifdef LADYBIRD_HAS_PRINTERS
    return QPrinterInfo::defaultPrinterName();
#else
    return {};
#endif
}

bool PrintPreviewDialog::saves_as_pdf() const
{
    return m_destination_combo->currentData().isNull();
}

void PrintPreviewDialog::update_destination()
{
    auto saves_pdf = saves_as_pdf();
    m_form->setRowVisible(m_printer_properties_button, !saves_pdf);
    m_form->setRowVisible(m_copies_spin_box, !saves_pdf);
    m_print_button->setText(saves_pdf ? "Save" : "Print");
#ifdef LADYBIRD_HAS_PRINTERS
    m_printer = nullptr;
    if (!saves_pdf)
        m_printer = std::make_unique<QPrinter>(QPrinterInfo::printerInfo(m_destination_combo->currentData().toString()), QPrinter::HighResolution);
#endif
}

void PrintPreviewDialog::show_printer_properties()
{
#ifdef LADYBIRD_HAS_PRINTERS
    if (!m_printer)
        return;
    auto const& paper = PAPER_SIZES[max(m_paper_combo->currentIndex(), 0)];
    m_printer->setPageSize(QPageSize { paper.page_size_id });
    m_printer->setPageOrientation(m_orientation_combo->currentIndex() == 1 ? QPageLayout::Landscape : QPageLayout::Portrait);
    m_printer->setCopyCount(m_copies_spin_box->value());

    // NB: The pages to print are chosen here, and the document prints as the dialog lays it out, not to a file.
    QPrintDialog dialog { m_printer.get(), this };
    dialog.setWindowTitle("Printer Properties");
    dialog.setOptions(QAbstractPrintDialog::PrintCollateCopies | QAbstractPrintDialog::PrintShowPageSize);
    // AD-HOC: Qt's own dialog, where there is one, offers a range of pages and prints when it is accepted. It is named
    //         for neither here, as the pages are chosen next to the preview and printed from there.
    // NB: Qt shows its widgets for the options as the dialog is shown, so the range is hidden once it is.
    QTimer::singleShot(0, &dialog, [&dialog] {
        if (auto* print_range = dialog.findChild<QWidget*>("gbPrintRange"))
            print_range->hide();
    });
    if (auto* button_box = dialog.findChild<QDialogButtonBox*>(); button_box && button_box->button(QDialogButtonBox::Ok))
        button_box->button(QDialogButtonBox::Ok)->setText("OK");
    if (dialog.exec() != QDialog::Accepted) {
        update_destination();
        return;
    }

    // NB: The user may pick another printer there, which keeps the settings they picked for it. A destination that is
    //     not one of the printers, such as a file, is not taken.
    if (auto index = m_destination_combo->findData(m_printer->printerName()); index >= 0 && m_printer->outputFileName().isEmpty()) {
        QSignalBlocker blocker { m_destination_combo };
        m_destination_combo->setCurrentIndex(index);
    } else {
        update_destination();
        return;
    }

    m_copies_spin_box->setValue(clamp(m_printer->copyCount(), 1, MAXIMUM_COPIES));
    auto page_size_id = m_printer->pageLayout().pageSize().id();
    for (size_t index = 0; index < array_size(PAPER_SIZES); ++index) {
        if (PAPER_SIZES[index].page_size_id == page_size_id)
            m_paper_combo->setCurrentIndex(static_cast<int>(index));
    }
    m_orientation_combo->setCurrentIndex(m_printer->pageLayout().orientation() == QPageLayout::Landscape ? 1 : 0);
#endif
}

void PrintPreviewDialog::update_print_button()
{
    auto page_indices = chosen_page_indices();
    m_print_button->setEnabled(m_pages_are_current && !m_print_job.has_value() && page_indices.has_value() && !page_indices->is_empty());
}

Optional<Vector<u64>> PrintPreviewDialog::chosen_page_indices() const
{
    auto page_count = static_cast<u64>(m_page_sizes.size());
    Vector<u64> page_indices;
    auto text = m_pages_edit->text().trimmed();
    if (text.isEmpty()) {
        for (u64 index = 0; index < page_count; ++index)
            page_indices.append(index);
        return page_indices;
    }

    // NB: The pages are numbered from 1, in ranges such as 2-4 that leave out their first or last page to mean the
    //     first or last page of the document. Pages print once each, in their order in the document.
    Vector<bool> chosen;
    chosen.resize(page_count);
    for (auto const& part : text.split(u',', Qt::SkipEmptyParts)) {
        auto range = part.trimmed();
        auto first_is_valid = true;
        auto last_is_valid = true;
        u64 first = 0;
        u64 last = 0;
        if (auto dash = range.indexOf(u'-'); dash < 0) {
            first = last = range.toULongLong(&first_is_valid);
        } else {
            auto first_text = range.left(dash).trimmed();
            auto last_text = range.mid(dash + 1).trimmed();
            first = first_text.isEmpty() ? 1 : first_text.toULongLong(&first_is_valid);
            last = last_text.isEmpty() ? page_count : last_text.toULongLong(&last_is_valid);
        }
        if (!first_is_valid || !last_is_valid || first < 1 || first > last || last > page_count)
            return {};
        for (auto page = first; page <= last; ++page)
            chosen[page - 1] = true;
    }
    for (u64 index = 0; index < page_count; ++index) {
        if (chosen[index])
            page_indices.append(index);
    }
    return page_indices;
}

void PrintPreviewDialog::print()
{
    if (!m_view || !m_pages_are_current || m_print_job.has_value())
        return;
    auto page_indices = chosen_page_indices();
    if (!page_indices.has_value() || page_indices->is_empty())
        return;

    PrintJob job { .generation = m_generation, .pdf_path = {} };
    if (saves_as_pdf()) {
        QFileDialog dialog { this, "Save as PDF", QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) };
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setNameFilter("PDF documents (*.pdf)");
        dialog.setDefaultSuffix("pdf");
        dialog.selectFile(pdf_file_name_for_title(m_job_title));
        if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
            return;
        job.pdf_path = dialog.selectedFiles().first();
    }

    m_print_job = AK::move(job);
    set_busy(true);
    m_view->print_session_to_pdf(m_generation, *page_indices);
}

void PrintPreviewDialog::did_print_to_pdf(u64 generation, Optional<Core::AnonymousBuffer> const& pdf)
{
    if (!m_print_job.has_value() || m_print_job->generation != generation)
        return;
    auto job = m_print_job.release_value();
    set_busy(false);

    Optional<QString> error;
    if (!pdf.has_value() || !pdf->is_valid()) {
        error = "The pages could not be printed.";
    } else if (!job.pdf_path.isEmpty()) {
        auto bytes = pdf->bytes();
        QSaveFile file { job.pdf_path };
        if (!file.open(QIODevice::WriteOnly) || file.write(reinterpret_cast<char const*>(bytes.data()), static_cast<qint64>(bytes.size())) != static_cast<qint64>(bytes.size()) || !file.commit())
            error = QString("The PDF document could not be saved: %1").arg(file.errorString());
    } else {
        error = send_to_printer(pdf->bytes());
    }

    if (error.has_value()) {
        QMessageBox::warning(this, "Print", *error);
        return;
    }
    accept();
}

Optional<QString> PrintPreviewDialog::send_to_printer([[maybe_unused]] ReadonlyBytes pdf)
{
#ifdef LADYBIRD_HAS_PRINTERS
    if (!m_printer)
        return "No printer is chosen.";

    // NB: The spooler reads the file before cupsPrintFile() returns, which is when the file is removed.
    QTemporaryFile file { QDir::tempPath() + "/ladybird-print-XXXXXX.pdf" };
    if (!file.open() || file.write(reinterpret_cast<char const*>(pdf.data()), static_cast<qint64>(pdf.size())) != static_cast<qint64>(pdf.size()) || !file.flush())
        return QString("The pages could not be written for the printer: %1").arg(file.errorString());

    auto const& paper = PAPER_SIZES[max(m_paper_combo->currentIndex(), 0)];
    auto is_landscape = m_orientation_combo->currentIndex() == 1;
    auto copies = QByteArray::number(m_copies_spin_box->value());

    // NB: The pages are as big as the paper, and turned to lie on it as the user chose, so the printer is asked for
    //     paper of that size and turns landscape pages to fit it.
    cups_option_t* options = nullptr;
    int option_count = 0;
    option_count = cupsAddOption("media", paper.media, option_count, &options);
    option_count = cupsAddOption("copies", copies.constData(), option_count, &options);
    option_count = cupsAddOption("multiple-document-handling", m_printer->collateCopies() ? "separate-documents-collated-copies" : "separate-documents-uncollated-copies", option_count, &options);
    if (m_printer->pageOrder() == QPrinter::LastPageFirst)
        option_count = cupsAddOption("outputorder", "reverse", option_count, &options);

    char const* sides = "one-sided";
    switch (m_printer->duplex()) {
    case QPrinter::DuplexNone:
        break;
    case QPrinter::DuplexLongSide:
        sides = "two-sided-long-edge";
        break;
    case QPrinter::DuplexShortSide:
        sides = "two-sided-short-edge";
        break;
    case QPrinter::DuplexAuto:
        sides = is_landscape ? "two-sided-short-edge" : "two-sided-long-edge";
        break;
    }
    option_count = cupsAddOption("sides", sides, option_count, &options);

    // NB: A printer that prints only in gray has no color mode to choose, so it is told none.
    if (QPrinterInfo::printerInfo(m_printer->printerName()).supportedColorModes().contains(QPrinter::Color))
        option_count = cupsAddOption("print-color-mode", m_printer->colorMode() == QPrinter::Color ? "color" : "monochrome", option_count, &options);

    // FIXME: Pass on the options of the printer's own driver that the user picks in its properties, which Qt keeps to
    //        itself.
    auto printer_name = m_printer->printerName().toUtf8();
    auto file_name = QFile::encodeName(file.fileName());
    auto title = (m_job_title.isEmpty() ? QString("Ladybird") : m_job_title).toUtf8();
    auto job_id = cupsPrintFile(printer_name.constData(), file_name.constData(), title.constData(), option_count, options);
    cupsFreeOptions(option_count, options);

    if (job_id == 0)
        return QString("The printer did not take the pages: %1").arg(QString::fromUtf8(cupsLastErrorString()));
    return {};
#else
    return "This build of Ladybird cannot print to printers.";
#endif
}

void PrintPreviewDialog::set_busy(bool busy)
{
    for (QWidget* widget : std::initializer_list<QWidget*> { m_destination_combo, m_printer_properties_button, m_pages_edit, m_copies_spin_box, m_paper_combo, m_orientation_combo, m_margins_combo })
        widget->setEnabled(!busy);
    if (busy)
        setCursor(Qt::BusyCursor);
    else
        unsetCursor();
    update_print_button();
}

bool PrintPreviewDialog::eventFilter(QObject* object, QEvent* event)
{
    if (object == m_scroll_area->viewport() && event->type() == QEvent::Resize)
        lay_out_pages();
    return QDialog::eventFilter(object, event);
}

}
