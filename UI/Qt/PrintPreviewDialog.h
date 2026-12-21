/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/RefPtr.h>
#include <AK/Vector.h>
#include <AK/WeakPtr.h>
#include <AK/kmalloc.h>
#include <LibCore/Forward.h>
#include <LibGfx/Forward.h>
#include <LibGfx/Size.h>
#include <LibWebCommon/Page/PrintSettings.h>

#include <QDialog>
#include <QString>

#include <memory>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPrinter;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QTimer;
class QVBoxLayout;

namespace Ladybird {

class RemoteView;

// The opportunity to print the top-level document of a view, which shows the pages that the document prints on with
// the paper and margins the user chooses, and sends them to a printer or saves them as a PDF document. The page waits
// until the dialog closes, which ends the print session.
class PrintPreviewDialog final : public QDialog {
public:
    AK_ALLOC_WITH_KMALLOC;

    PrintPreviewDialog(QWidget* parent, RemoteView&);
    virtual ~PrintPreviewDialog() override;

protected:
    virtual bool eventFilter(QObject*, QEvent*) override;

private:
    class PageWidget;

    // Where the pages go when the user prints them.
    struct PrintJob {
        u64 generation { 0 };
        // The file to save the PDF document as, or empty to send it to the printer chosen.
        QString pdf_path;
    };

    Web::PrintSettings settings() const;
    void update_settings();
    void did_update(u64 generation, Vector<Gfx::FloatSize> const& page_sizes);
    void did_render(u64 generation, size_t page_index, RefPtr<Gfx::Bitmap const>);

    static QString default_printer_name();
    bool saves_as_pdf() const;
    void update_destination();
    void show_printer_properties();
    void update_print_button();
    // The indices of the pages that the user chose to print, in order, or nothing for a choice that is not valid.
    Optional<Vector<u64>> chosen_page_indices() const;
    void print();
    void did_print_to_pdf(u64 generation, Optional<Core::AnonymousBuffer> const&);
    // Sends the PDF document to the printer chosen. Returns an error message for the user if it cannot.
    Optional<QString> send_to_printer(ReadonlyBytes pdf);
    void set_busy(bool);

    // The logical pixels of the preview per CSS pixel of the pages, which fits the widest page in the preview.
    double preview_scale() const;
    void lay_out_pages();
    void schedule_page_requests();
    void request_visible_pages();
    void end_print_session();

    WeakPtr<RemoteView> m_view;
    u64 m_generation { 0 };
    // Whether the pages of the newest settings are known.
    bool m_pages_are_current { false };
    Optional<PrintJob> m_print_job;
    QString m_job_title;
    Vector<Gfx::FloatSize> m_page_sizes;
    Vector<PageWidget*> m_page_widgets;

    QScrollArea* m_scroll_area { nullptr };
    QWidget* m_pages_container { nullptr };
    QVBoxLayout* m_pages_layout { nullptr };
    QFormLayout* m_form { nullptr };
    QComboBox* m_destination_combo { nullptr };
    QPushButton* m_printer_properties_button { nullptr };
    QLineEdit* m_pages_edit { nullptr };
    QSpinBox* m_copies_spin_box { nullptr };
    QComboBox* m_paper_combo { nullptr };
    QComboBox* m_orientation_combo { nullptr };
    QComboBox* m_margins_combo { nullptr };
    QLabel* m_page_count_label { nullptr };
    QPushButton* m_print_button { nullptr };
    QTimer* m_page_request_timer { nullptr };
#ifdef LADYBIRD_HAS_PRINTERS
    // The printer chosen, with the settings of it that the user picked in its properties.
    std::unique_ptr<QPrinter> m_printer;
#endif
};

}
