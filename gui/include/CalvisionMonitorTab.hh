#ifndef INCLUDED_CalvisionMonitorTab_hh
#define INCLUDED_CalvisionMonitorTab_hh

#include <QDateTime>
#include <QMap>
#include <QMetaType>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>

class QLabel;
class QCheckBox;
class QDialog;
class QGridLayout;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTabWidget;
class QThread;
class QTimer;
class CalvisionWaveformPlot;
class CalvisionHistogramPlot;

struct CalvisionMonitorTrace {
  QString label;
  QVector<float> samples;
};

struct CalvisionFersBoardEvent {
  int board = -1;
  int pid = 0;
  float hv_vmon = 0.0f;
  float hv_imon = 0.0f;
  float temp_det = 0.0f;
  float temp_fpga = 0.0f;
  quint64 trigger_id = 0;
  quint64 chmask = 0;
  QVector<quint16> hg;
  QVector<quint16> lg;
  QVector<quint32> toa;
  QVector<quint16> tot;
};

struct CalvisionMonitorSnapshot {
  uint32_t run_n = 0;
  uint32_t event_n = 0;
  uint32_t trigger_n = 0;
  qint64 file_size = 0;
  QDateTime file_time;
  QString status;
  QVector<CalvisionMonitorTrace> traces;
  QVector<CalvisionFersBoardEvent> fers_events;
  QMap<int, quint32> drs_tr0_threshold_dac;
  QMap<int, quint32> drs_tr0_dc_offset_dac;
  QMap<int, quint32> drs_channel_dc_offset_dac;
};

struct CalvisionFersHistogramChannel {
  int board = -1;
  int kind = 0;
  int channel = 0;
  QVector<quint32> bins;
};

struct CalvisionFersHistogramSnapshot {
  uint32_t run_n = 0;
  uint32_t event_n = 0;
  uint32_t trigger_n = 0;
  quint64 event_count = 0;
  quint64 fers_event_count = 0;
  quint64 queue_drop_count = 0;
  quint64 parse_error_count = 0;
  quint64 publish_count = 0;
  qint64 file_size = 0;
  QDateTime file_time;
  QString status;
  QVector<int> boards;
  QVector<CalvisionFersHistogramChannel> histograms;
};

Q_DECLARE_METATYPE(CalvisionMonitorTrace)
Q_DECLARE_METATYPE(CalvisionFersBoardEvent)
Q_DECLARE_METATYPE(CalvisionMonitorSnapshot)
Q_DECLARE_METATYPE(CalvisionFersHistogramChannel)
Q_DECLARE_METATYPE(CalvisionFersHistogramSnapshot)

class CalvisionMonitorReader : public QObject {
  Q_OBJECT
public:
  explicit CalvisionMonitorReader(QObject *parent = nullptr);

public slots:
  void start();
  void stop();
  void setDumpPath(const QString &path);

signals:
  void snapshotReady(const CalvisionMonitorSnapshot &snapshot);
  void statusReady(const QString &status);

private slots:
  void poll();

private:
  QString m_dump_path;
  QDateTime m_last_modified;
  qint64 m_last_size;
  QTimer *m_timer;
  bool m_stopping;
};

class CalvisionFersHistogramReader : public QObject {
  Q_OBJECT
public:
  explicit CalvisionFersHistogramReader(QObject *parent = nullptr);

public slots:
  void start();
  void stop();
  void setHistogramPath(const QString &path);

signals:
  void histogramReady(const CalvisionFersHistogramSnapshot &snapshot);
  void statusReady(const QString &status);

private slots:
  void poll();

private:
  QString m_histogram_path;
  QDateTime m_last_modified;
  qint64 m_last_size;
  QTimer *m_timer;
  bool m_stopping;
};

class CalvisionMonitorTab : public QWidget {
  Q_OBJECT
public:
  explicit CalvisionMonitorTab(QWidget *parent = nullptr);
  ~CalvisionMonitorTab() override;

  void setDumpPath(const QString &path);
  void setHistogramPath(const QString &path);

signals:
  void dumpPathChanged(const QString &path);
  void histogramPathChanged(const QString &path);

private slots:
  void handleSnapshot(const CalvisionMonitorSnapshot &snapshot);
  void handleFersHistogramSnapshot(const CalvisionFersHistogramSnapshot &snapshot);
  void handleStatus(const QString &status);
  void handleFersHistogramStatus(const QString &status);
  void redrawSelectedSnapshot();
  void showDrsChannelDialog(int board);
  void showFersChannelDialog(int board);
  void redrawFersHistograms();
  void resetFersHistograms();

private:
  void updateTraceControls(const CalvisionMonitorSnapshot &snapshot);
  void syncTraceAggregateChecks();
  QSet<int> availableDrsChannels(int board) const;
  void ensureDrsBoardChannels(int board);
  void setDrsBoardChannels(int board, bool enabled);
  void setDrsGroupChannels(int board, int group, bool enabled);
  void updateDrsChannelDialogChecks(int board);
  void updateFersControls(const QVector<int> &boards);
  void ensureFersBoardChannels(int board);
  void setFersBoardChannels(int board, bool enabled);
  void syncFersControls();
  void updateFersChannelDialogChecks(int board);

  QLineEdit *m_path;
  QLineEdit *m_histogram_path;
  QLabel *m_event_label;
  QLabel *m_status_label;
  QTabWidget *m_tabs;
  QWidget *m_drs_page;
  QWidget *m_trace_board_widget;
  QGridLayout *m_trace_board_layout;
  QScrollArea *m_trace_scroll;
  QWidget *m_trace_widget;
  QGridLayout *m_trace_layout;
  QCheckBox *m_drs_voltage_check;
  CalvisionWaveformPlot *m_plot;
  QWidget *m_fers_page;
  QLabel *m_fers_status_label;
  QPushButton *m_fers_reset_button;
  QCheckBox *m_fers_all_check;
  QWidget *m_fers_board_widget;
  QGridLayout *m_fers_board_layout;
  QTabWidget *m_fers_hist_tabs;
  CalvisionHistogramPlot *m_fers_hg_plot;
  CalvisionHistogramPlot *m_fers_lg_plot;
  CalvisionHistogramPlot *m_fers_toa_plot;
  CalvisionHistogramPlot *m_fers_tot_plot;
  CalvisionMonitorReader *m_reader;
  QThread *m_thread;
  CalvisionFersHistogramReader *m_histogram_reader;
  QThread *m_histogram_thread;
  CalvisionMonitorSnapshot m_last_snapshot;
  CalvisionFersHistogramSnapshot m_last_fers_histogram;
  QMap<QString, QCheckBox*> m_trace_checks;
  QMap<int, QCheckBox*> m_trace_board_checks;
  QMap<int, QPushButton*> m_trace_channel_buttons;
  QMap<int, QDialog*> m_trace_channel_dialogs;
  QMap<int, QMap<int, QCheckBox*> > m_trace_channel_dialog_checks;
  QMap<int, QMap<int, QCheckBox*> > m_trace_channel_dialog_group_checks;
  QMap<int, QSet<int> > m_drs_enabled_channels;
  QSet<QString> m_drs_enabled_tr0_labels;
  QMap<int, QCheckBox*> m_fers_board_checks;
  QMap<int, QPushButton*> m_fers_channel_buttons;
  QMap<int, QDialog*> m_fers_channel_dialogs;
  QMap<int, QMap<int, QCheckBox*> > m_fers_channel_dialog_checks;
  QMap<int, QSet<int> > m_fers_enabled_channels;
  bool m_have_snapshot;
  bool m_have_fers_histogram;
  bool m_updating_trace_controls;
  bool m_updating_fers_controls;
};

#endif
