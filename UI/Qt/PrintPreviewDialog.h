/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/RefPtr.h>
#include <AK/Vector.h>
#include <AK/WeakPtr.h>
#include <AK/kmalloc.h>
#include <LibGfx/Forward.h>
#include <LibGfx/Size.h>
#include <LibWebCommon/Page/PrintSettings.h>

#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;

namespace Ladybird {

class RemoteView;

// The opportunity to print the top-level document of a view, which shows the pages that the document prints on with
// the paper and margins the user chooses. The page waits until the dialog closes, which ends the print session.
class PrintPreviewDialog final : public QDialog {
public:
    AK_ALLOC_WITH_KMALLOC;

    PrintPreviewDialog(QWidget* parent, RemoteView&);
    virtual ~PrintPreviewDialog() override;

protected:
    virtual bool eventFilter(QObject*, QEvent*) override;

private:
    class PageWidget;

    Web::PrintSettings settings() const;
    void update_settings();
    void did_update(u64 generation, Vector<Gfx::FloatSize> const& page_sizes);
    void did_render(u64 generation, size_t page_index, RefPtr<Gfx::Bitmap const>);

    // The logical pixels of the preview per CSS pixel of the pages, which fits the widest page in the preview.
    double preview_scale() const;
    void lay_out_pages();
    void schedule_page_requests();
    void request_visible_pages();
    void end_print_session();

    WeakPtr<RemoteView> m_view;
    u64 m_generation { 0 };
    Vector<Gfx::FloatSize> m_page_sizes;
    Vector<PageWidget*> m_page_widgets;

    QScrollArea* m_scroll_area { nullptr };
    QWidget* m_pages_container { nullptr };
    QVBoxLayout* m_pages_layout { nullptr };
    QComboBox* m_paper_combo { nullptr };
    QComboBox* m_orientation_combo { nullptr };
    QComboBox* m_margins_combo { nullptr };
    QLabel* m_page_count_label { nullptr };
    QPushButton* m_print_button { nullptr };
    QTimer* m_page_request_timer { nullptr };
};

}
