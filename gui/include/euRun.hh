#include "ui_euRun.h"
#include "RunControlModel.hh"

#include <QFileDialog>
#include <QMainWindow>
#include <QMessageBox>
#include <QCloseEvent>
#include <QItemDelegate>
#include <QDir>
#include <QPainter>
#include <QTimer>
#include <QInputDialog>
#include <QSettings>
#include <QString>
#include <QGridLayout>

#include <string>

class CalvisionDeviceTab;
class CalvisionConfTab;
class CalvisionDrsTab;
class CalvisionFersTab;
class CalvisionLogTab;
class CalvisionMonitorTab;
class QTabWidget;


class RunControlGUI : public QMainWindow,
		      public Ui::wndRun{



   Q_OBJECT
public:
  explicit RunControlGUI(const std::string &runcontrol_address = "tcp://localhost:44000");
  void SetInstance(eudaq::RunControlUP rc);
  void Exec();
private slots:
  void on_checkBox_stateChanged(int arg1);

private:
  void closeEvent(QCloseEvent *event) override;
			
private slots:
  void DisplayTimer();  
  void on_btnInit_clicked();
  void on_btnConfig_clicked();
  void on_btnStart_clicked();
  void on_btnSetRunNumber_clicked();
  void on_txtNextRunNumber_returnPressed();
  void on_chkFersTriggerEnabled_toggled(bool checked);
  void on_chkFersT0T1OutDisableAtStop_toggled(bool checked);
  void on_btnStop_clicked();
  void on_btnReset_clicked();
  void on_btnTerminate_clicked();
  void on_btnLog_clicked();
  void on_btnLoadDataPath_clicked();
  void onCustomContextMenu(const QPoint &point);

private:
  eudaq::Status::State updateInfos();
  bool loadInitFile();
  bool loadConfigFile();
  bool addStatusDisplay(std::pair<eudaq::ConnectionSPC, eudaq::StatusSPC> connection);
  bool removeStatusDisplay(std::pair<eudaq::ConnectionSPC, eudaq::StatusSPC> connection);
  bool updateStatusDisplay();
  bool addToGrid(const QString &objectName, QString displayedName="");
  bool addAdditionalStatus(std::string info);
  bool checkFile(QString file, QString usecase);
  bool applyManualRunNumber(bool warn_if_empty);

  void store_config();
  QString getSelectedDataPath() const;
  QString getRunDirectory(uint32_t run_n) const;
  void ensureDirectoryExists(const QString &path) const;
  void applyOutputPathToInitConfig();
  void applyOutputPathToRunConfig();
  void applyDrsPayloadModeToRunConfig();
  void applyEventBuildModeToRunConfig();
  void setupDevicesTab();
  void syncDeviceBoardCounts();
  void requestFersHvMonitorUpdate();
  void requestFersHvSwitch(int board, bool on);
  void requestFersTriggerSetEnabled(bool enabled);
  void applyFersTriggerStartStateToRunConfig();
  void requestFersT0T1OutDisableAtStop(bool enabled);
  void applyFersT0T1OutDisableAtStopToRunConfig();
  void showOperationState(const QString &state, const QString &color);
  void refreshConfiguredOutputTargets();
  void saveConfigurationSnapshot(const QString &path,
                                 eudaq::ConfigurationSPC conf) const;
  static std::map<int, QString> m_map_state_str;
  std::map<QString, QString> m_map_label_str;
  eudaq::RunControlUP m_rc;
  RunControlModel m_model_conns;
  QItemDelegate m_delegate;
  QTimer m_timer_display;
  std::map<QString, QLabel*> m_str_label;
  std::map<eudaq::ConnectionSPC, eudaq::StatusSPC> m_map_conn_status_last;
  uint32_t m_run_n_qsettings;
  int m_display_col, m_display_row;
  QMenu* contextMenu;
  bool m_lastexit_success;
  eudaq::LogSender m_log;
  bool m_save_config_at_run_start;
  std::string m_runcontrol_address;
  QTabWidget *m_main_tabs;
  CalvisionConfTab *m_conf_tab;
  CalvisionDeviceTab *m_device_tab;
  CalvisionDrsTab *m_drs_tab;
  CalvisionFersTab *m_fers_tab;
  CalvisionLogTab *m_log_tab;
  CalvisionMonitorTab *m_monitor_tab;
};
