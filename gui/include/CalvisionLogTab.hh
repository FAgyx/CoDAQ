#ifndef INCLUDED_CalvisionLogTab_hh
#define INCLUDED_CalvisionLogTab_hh

#include "LogCollectorModel.hh"
#include "eudaq/CommandReceiver.hh"
#include "eudaq/LogMessage.hh"
#include "eudaq/TransportServer.hh"

#include <QWidget>

#include <fstream>
#include <atomic>
#include <memory>
#include <string>
#include <thread>

class QComboBox;
class QLabel;
class QLineEdit;
class QTreeView;
class LogTabItemDelegate;

class CalvisionLogTab : public QWidget, public eudaq::CommandReceiver {
  Q_OBJECT
public:
  explicit CalvisionLogTab(const std::string &name,
                           const std::string &runcontrol,
                           QWidget *parent = nullptr);
  ~CalvisionLogTab() override;

  void startCollector();
  void shutdownCollector();

  void OnInitialise() override;
  void OnConfigure() override;
  void OnStartRun() override;
  void OnStopRun() override;
  void OnTerminate() override;
  void OnReset() override;

signals:
  void receivedLogMessage(const eudaq::LogMessage &msg);

private slots:
  void addMessage(const eudaq::LogMessage &msg);
  void updateDisplayLevel(int index);
  void updateDisplaySource(const QString &text);
  void updateSearch();
  void showMessageDetails(const QModelIndex &index);

private:
  void setupUi();
  void startLogServer();
  void closeLogServer();
  void logThread();
  void logHandler(eudaq::TransportEvent &ev);
  void addSender(const std::string &type, const std::string &name = "");
  void receiveLogMessage(const eudaq::LogMessage &msg);
  void openRunLogFile();
  void updateFilePatternFromInit();
  void updateFilePatternFromConfig();
  void setStatusText(const QString &text);
  static void registerMetaTypes();

  QComboBox *m_level;
  QComboBox *m_from;
  QLineEdit *m_search;
  QTreeView *m_view;
  QLabel *m_status;
  LogCollectorModel m_model;
  std::unique_ptr<LogTabItemDelegate> m_delegate;
  std::unique_ptr<eudaq::TransportServer> m_log_server;
  std::thread m_log_thread;
  std::atomic<bool> m_log_thread_exit;
  bool m_started;
  std::ofstream m_log_file;
  std::string m_file_pattern;
};

#endif
