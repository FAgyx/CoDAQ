#include <QApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QSaveFile>
#include <QTabWidget>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <vector>
#include "euRun.hh"
#include "CalvisionConfTab.hh"
#include "CalvisionDeviceTab.hh"
#include "CalvisionDrsTab.hh"
#include "CalvisionFersTab.hh"
#include "CalvisionLogTab.hh"
#include "CalvisionMonitorTab.hh"
#include "Colours.hh"
#include "eudaq/FileNamer.hh"
#include "eudaq/Config.hh"

using std::cout;
using std::endl;

namespace {
QString patternFileName(const std::string &pattern, const QString &fallback) {
  QFileInfo info(QString::fromStdString(pattern));
  QString filename = info.fileName();
  return filename.isEmpty() ? fallback : filename;
}

QString runStateHtml(const QString &state, const QString &color) {
  return QString("<font size=12 color='%1'><b>Current State: %2 </b></font>")
      .arg(color, state);
}

QString hardwareConfigArchiveName(const QString &producer_name,
                                  const QString &family) {
  QString safe_name = producer_name;
  for (QChar &ch : safe_name) {
    if (!ch.isLetterOrNumber() && ch != '-' && ch != '_') {
      ch = '_';
    }
  }
  return family + "_config_" + safe_name + ".txt";
}

void copyHardwareConfig(const QString &source_path,
                        const QString &destination_path) {
  QFile source(source_path);
  if (!source.open(QIODevice::ReadOnly)) {
    EUDAQ_THROW("Unable to read hardware configuration "
                + source_path.toStdString() + ": "
                + source.errorString().toStdString());
  }

  QSaveFile destination(destination_path);
  if (!destination.open(QIODevice::WriteOnly)) {
    EUDAQ_THROW("Unable to create hardware configuration snapshot "
                + destination_path.toStdString() + ": "
                + destination.errorString().toStdString());
  }

  const QByteArray contents = source.readAll();
  if (source.error() != QFileDevice::NoError) {
    EUDAQ_THROW("Unable to read hardware configuration "
                + source_path.toStdString() + ": "
                + source.errorString().toStdString());
  }
  if (destination.write(contents) != contents.size()) {
    EUDAQ_THROW("Unable to write hardware configuration snapshot "
                + destination_path.toStdString() + ": "
                + destination.errorString().toStdString());
  }
  if (!destination.commit()) {
    EUDAQ_THROW("Unable to commit hardware configuration snapshot "
                + destination_path.toStdString() + ": "
                + destination.errorString().toStdString());
  }
}

struct StatusGridTag {
  const char *tag;
  const char *label;
};

constexpr int kStatusPairsPerRow = 3;

std::string runControlClientAddress(std::string address) {
  const std::string prefix = "tcp://";
  if (address.rfind(prefix, 0) != 0) {
    return address;
  }
  const std::string rest = address.substr(prefix.size());
  if (rest.empty()) {
    return "tcp://localhost:44000";
  }
  bool all_digits = true;
  for (char ch : rest) {
    if (!std::isdigit(static_cast<unsigned char>(ch))) {
      all_digits = false;
      break;
    }
  }
  if (all_digits) {
    return "tcp://localhost:" + rest;
  }
  if (rest[0] == ':') {
    return "tcp://localhost" + rest;
  }
  return address;
}

const std::vector<StatusGridTag> kBuilderStatusTags = {
    {"_SERVER", "dc_SERVER"},
    {"EventBuildMode", "Event Mode"},
    {"FastBuilder", "Builder Enabled"},
    {"FastBuilderN", "Builders"},
    {"FastCompleteN", "Built Events"},
    {"FastIncompleteN", "Incomplete Events"},
    {"FastDuplicateN", "Duplicate Fragments"},
    {"FastQueueDepth", "Builder Queue"},
    {"FastQueueFullN", "Queue Full"},
    {"FastWriterQueueMB", "Writer Queue MB"},
    {"FastWriterQueueFullN", "Writer Queue Full"},
    {"FastEnqueueAvgUs", "Enqueue Avg us"},
    {"FastEnqueueMaxUs", "Enqueue Max us"},
    {"FastSerializeAvgUs", "Serialize Avg us"},
    {"FastSerializeMaxUs", "Serialize Max us"},
    {"FastWriteAvgUs", "Write Avg us"},
    {"FastWriteMaxUs", "Write Max us"},
    {"FastFileMB", "Output MB"},
    {"FastRouteDropN", "Route Drops"}
};
}

RunControlGUI::RunControlGUI(const std::string &runcontrol_address)
  : QMainWindow(nullptr),
    m_display_col(0),
    m_save_config_at_run_start(true),
    m_runcontrol_address(runControlClientAddress(runcontrol_address)),
    m_display_row(0),
    m_main_tabs(nullptr),
    m_conf_tab(nullptr),
    m_device_tab(nullptr),
    m_drs_tab(nullptr),
    m_fers_tab(nullptr),
    m_log_tab(nullptr),
    m_monitor_tab(nullptr){
    m_map_label_str = {{"RUN", "Run Number"}};
    qRegisterMetaType<QModelIndex>("QModelIndex");
    setupUi(this);
    setupDevicesTab();

    lblInit->hide();
    txtInitFileName->hide();
    btnLoadInit->hide();
    lblConfig->hide();
    txtConfigFileName->hide();
    btnLoadConf->hide();
    txtInitFileName->clear();
    txtConfigFileName->clear();
    if (auto grid = qobject_cast<QGridLayout*>(grpControl->layout())) {
      grid->removeWidget(lblInit);
      grid->removeWidget(txtInitFileName);
      grid->removeWidget(btnLoadInit);
      grid->removeWidget(lblConfig);
      grid->removeWidget(txtConfigFileName);
      grid->removeWidget(btnLoadConf);
      grid->removeWidget(btnInit);
      grid->removeWidget(btnConfig);
      grid->addWidget(btnInit, 0, 3);
      grid->addWidget(btnConfig, 0, 4);
    }

  lblCurrent->setText(m_map_state_str.at(eudaq::Status::STATE_UNINIT));
  for(auto &label_str: m_map_label_str) {
    QLabel *lblname = new QLabel(grpStatus);
    lblname->setObjectName("lbl_st_" + label_str.first);
    lblname->setText(label_str.second + ": ");
    QLabel *lblvalue = new QLabel(grpStatus);
    lblvalue->setObjectName("txt_st_" + label_str.first);
    grpGrid->addWidget(lblname, m_display_row, m_display_col * 2);
    grpGrid->addWidget(lblvalue, m_display_row, m_display_col * 2 + 1);
    m_str_label[label_str.first] = lblvalue;
    if (++m_display_col >= kStatusPairsPerRow){
      ++m_display_row;
      m_display_col = 0;
    }
  }

  viewConn->setModel(&m_model_conns);
  viewConn->setItemDelegate(&m_delegate);

  viewConn->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(viewConn, SIGNAL(customContextMenuRequested(const QPoint &)),
          this, SLOT(onCustomContextMenu(const QPoint &)));

  QRect geom(-1,-1, 150, 200);
  QRect geom_from_last_program_run;
  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2");
  m_run_n_qsettings = settings.value("runnumber", 0).toUInt();
  m_lastexit_success = settings.value("successexit", 1).toUInt();
  geom_from_last_program_run.setSize(settings.value("size", geom.size()).toSize());
  geom_from_last_program_run.moveTo(settings.value("pos", geom.topLeft()).toPoint());
  txtDataPath
    ->setText(settings.value("lastDataPath", QDir::currentPath()).toString());
  comboDrsPayloadMode->clear();
  comboDrsPayloadMode->addItem("Decoded DRS", "decoded");
  comboDrsPayloadMode->addItem("Compact DRS", "compact");
  QString drs_payload_mode =
      settings.value("drsPayloadMode", "decoded").toString().toLower();
  int drs_payload_index = comboDrsPayloadMode->findData(drs_payload_mode);
  if (drs_payload_index < 0) {
    drs_payload_index = 0;
  }
  comboDrsPayloadMode->setCurrentIndex(drs_payload_index);

  comboEventBuildMode->clear();
  comboEventBuildMode->addItem("Built events", "built");
  comboEventBuildMode->addItem("No event building", "none");
  const QString event_build_mode =
      settings.value("eventBuildMode", "built").toString().toLower();
  int event_build_index = comboEventBuildMode->findData(event_build_mode);
  if (event_build_index < 0) {
    event_build_index = 0;
  }
  comboEventBuildMode->setCurrentIndex(event_build_index);
  chkFersTriggerEnabled->setChecked(
      settings.value("fersTriggerEnabled", true).toBool());
  chkFersT0T1OutDisableAtStop->setChecked(
      settings.value("fersT0T1OutDisableAtStop",
                     settings.value("zeroT0OutOnStop", true)).toBool());
  if (m_device_tab) {
    m_device_tab->setFersT0T1OutDisableAtStop(
        chkFersT0T1OutDisableAtStop->isChecked());
  }

  settings.endGroup();

  QSize fsize = frameGeometry().size();
  if((geom.x() == -1)||(geom.y() == -1)||(geom.width() == -1)||(geom.height() == -1)) {
    if((geom_from_last_program_run.x() == -1)||(geom_from_last_program_run.y() == -1)||(geom_from_last_program_run.width() == -1)||(geom_from_last_program_run.height() == -1)) {
      geom.setX(x());
      geom.setY(y());
      geom.setWidth(fsize.width());
      geom.setHeight(fsize.height());
      move(geom.topLeft());
      resize(geom.size());
    } else {
      move(geom_from_last_program_run.topLeft());
      resize(geom_from_last_program_run.size());
    }
  }

  setWindowTitle("coDAQ Run Control " PACKAGE_VERSION);
  connect(&m_timer_display, SIGNAL(timeout()), this, SLOT(DisplayTimer()));
  m_timer_display.start(1000); // internal update time of GUI
  btnInit->setEnabled(1);
  btnConfig->setEnabled(0);
  btnStart->setEnabled(1);
  btnStop->setEnabled(1);
  btnReset->setEnabled(1);
  btnTerminate->setEnabled(1);
  btnLog->setEnabled(1);

  QSettings settings_output("Calvision", "coDAQ");
  settings_output.beginGroup("euRun2");
  settings_output.setValue("successexit", 0);
  settings_output.endGroup();
}

void RunControlGUI::SetInstance(eudaq::RunControlUP rc){
  m_rc = std::move(rc);
  if(m_lastexit_success)
    m_rc->SetRunN(m_run_n_qsettings);
  else
    m_rc->SetRunN(m_run_n_qsettings+1);
  auto thd_rc = std::thread(&eudaq::RunControl::Exec, m_rc.get());
  thd_rc.detach();
  if (m_log_tab) {
    QTimer::singleShot(500, this, [this]() {
      if (m_log_tab) {
        m_log_tab->startCollector();
      }
    });
  }
}

void RunControlGUI::setupDevicesTab() {
  QWidget *run_control_page = takeCentralWidget();
  m_main_tabs = new QTabWidget(this);
  setCentralWidget(m_main_tabs);
  if (run_control_page) {
    m_main_tabs->addTab(run_control_page, "Run Control");
  }
  m_log_tab = new CalvisionLogTab("log", m_runcontrol_address, m_main_tabs);
  m_main_tabs->addTab(m_log_tab, "Log");
  m_device_tab = new CalvisionDeviceTab(m_main_tabs);
  m_main_tabs->addTab(m_device_tab, "Devices");
  m_fers_tab = new CalvisionFersTab(m_main_tabs);
  m_fers_tab->setHvMonitorUpdateCallback([this]() {
    requestFersHvMonitorUpdate();
  });
  m_fers_tab->setHvSwitchCallback([this](int board, bool on) {
    requestFersHvSwitch(board, on);
  });
  m_main_tabs->addTab(m_fers_tab, "FERS");
  m_drs_tab = new CalvisionDrsTab(m_main_tabs);
  m_main_tabs->addTab(m_drs_tab, "DRS");
  syncDeviceBoardCounts();
  m_monitor_tab = new CalvisionMonitorTab(m_main_tabs);
  m_main_tabs->addTab(m_monitor_tab, "Monitor");
  m_conf_tab = new CalvisionConfTab(m_main_tabs);
  m_main_tabs->addTab(m_conf_tab, "Conf");
}

void RunControlGUI::syncDeviceBoardCounts() {
  if (!m_device_tab) {
    return;
  }
  if (m_fers_tab) {
    m_fers_tab->setBoardCount(m_device_tab->configuredFersBoardColumns());
  }
  if (m_drs_tab) {
    m_drs_tab->setBoardCount(m_device_tab->configuredDrsBoardColumns());
  }
}

void RunControlGUI::requestFersHvMonitorUpdate() {
  if (!m_rc) {
    return;
  }

  const auto map_conn_status = m_rc->GetActiveConnectionStatusMap();
  int requested = 0;
  for (const auto &conn_status : map_conn_status) {
    if (!conn_status.first || !conn_status.second ||
        conn_status.first->GetType() != "Producer") {
      continue;
    }
    const QString producer =
        QString::fromStdString(conn_status.first->GetName());
    if (!producer.startsWith("my_fers")) {
      continue;
    }
    if (conn_status.second->GetState() == eudaq::Status::STATE_RUNNING) {
      continue;
    }
    m_rc->SendUserCommand("FERS_UPDATE_HV_MONITOR", "", conn_status.first);
    ++requested;
  }

  if (requested == 0) {
    EUDAQ_WARN("No stopped/configured FERS producer available for HV monitor update");
  } else {
    EUDAQ_INFO("Requested FERS HV monitor update from "
               + std::to_string(requested) + " producer(s)");
  }
}

void RunControlGUI::requestFersHvSwitch(int board, bool on) {
  if (!m_rc) {
    return;
  }

  const QString target = QString("my_fers%1").arg(board);
  const auto map_conn_status = m_rc->GetActiveConnectionStatusMap();
  bool found = false;
  bool requested = false;
  for (const auto &conn_status : map_conn_status) {
    if (!conn_status.first || !conn_status.second ||
        conn_status.first->GetType() != "Producer") {
      continue;
    }
    const QString producer =
        QString::fromStdString(conn_status.first->GetName());
    if (producer != target) {
      continue;
    }
    found = true;
    if (conn_status.second->GetState() == eudaq::Status::STATE_RUNNING) {
      EUDAQ_WARN("Ignoring FERS HV switch request while DAQ is running: "
                 + producer.toStdString());
      break;
    }
    const std::string param = std::string("0 ") + (on ? "1" : "0");
    m_rc->SendUserCommand("FERS_SET_HV_ONOFF", param, conn_status.first);
    requested = true;
    break;
  }

  if (!found) {
    EUDAQ_WARN("No FERS producer found for HV switch request: "
               + target.toStdString());
  } else if (requested) {
    EUDAQ_INFO("Requested " + target.toStdString() + " HV "
               + std::string(on ? "ON" : "OFF"));
  }
}

void RunControlGUI::requestFersTriggerSetEnabled(bool enabled) {
  if (!m_rc) {
    return;
  }

  const auto map_conn_status = m_rc->GetActiveConnectionStatusMap();
  int requested = 0;
  int found_fers = 0;
  for (const auto &conn_status : map_conn_status) {
    if (!conn_status.first || !conn_status.second ||
        conn_status.first->GetType() != "Producer") {
      continue;
    }
    const QString producer =
        QString::fromStdString(conn_status.first->GetName());
    if (!producer.startsWith("my_fers")) {
      continue;
    }
    ++found_fers;
    m_rc->SendUserCommand("FERS_SET_TRIGGER_ENABLED",
                          enabled ? "1" : "0", conn_status.first);
    ++requested;
  }

  if (requested == 0) {
    EUDAQ_INFO("FERS accepted triggers will start "
               + std::string(enabled ? "ENABLED" : "DISABLED")
               + "; no FERS producer is connected yet");
  } else {
    EUDAQ_INFO("Requested FERS accepted triggers "
               + std::string(enabled ? "ENABLED" : "DISABLED")
               + " for " + std::to_string(requested) + " producer(s)");
  }

  if (found_fers == 0) {
    return;
  }
}

void RunControlGUI::applyFersTriggerStartStateToRunConfig() {
  if (!m_rc || !chkFersTriggerEnabled) {
    return;
  }
  auto conf = std::const_pointer_cast<eudaq::Configuration>(
      m_rc->GetConfiguration());
  if (!conf) {
    return;
  }

  const QString cur_section =
      QString::fromStdString(conf->GetCurrentSectionName());
  const std::string enabled = chkFersTriggerEnabled->isChecked() ? "1" : "0";
  for (const auto &conn : m_rc->GetActiveConnections()) {
    if (!conn || conn->GetType() != "Producer") {
      continue;
    }
    const QString producer = QString::fromStdString(conn->GetName());
    if (!producer.startsWith("my_fers")) {
      continue;
    }
    const std::string section = conn->GetType() + "." + conn->GetName();
    if (!conf->HasSection(section)) {
      continue;
    }
    conf->SetSection(section);
    conf->SetString("FERS_TRIGGER_ENABLED_AT_START", enabled);
  }
  if (!cur_section.isEmpty()) {
    conf->SetSection(cur_section.toStdString());
  }
}

void RunControlGUI::requestFersT0T1OutDisableAtStop(bool enabled) {
  if (!m_rc) {
    return;
  }

  const auto map_conn_status = m_rc->GetActiveConnectionStatusMap();
  int requested = 0;
  for (const auto &conn_status : map_conn_status) {
    if (!conn_status.first || !conn_status.second ||
        conn_status.first->GetType() != "Producer") {
      continue;
    }
    const QString producer =
        QString::fromStdString(conn_status.first->GetName());
    if (!producer.startsWith("my_fers")) {
      continue;
    }
    m_rc->SendUserCommand("FERS_SET_T0T1_OUT_DISABLE_AT_STOP",
                          enabled ? "1" : "0", conn_status.first);
    ++requested;
  }

  if (requested == 0) {
    EUDAQ_INFO("FERS T0/T1-out stop disable is "
               + std::string(enabled ? "ENABLED" : "DISABLED")
               + "; no FERS producer is connected yet");
  } else {
    EUDAQ_INFO("Requested FERS T0/T1-out stop disable "
               + std::string(enabled ? "ENABLED" : "DISABLED")
               + " for " + std::to_string(requested) + " producer(s)");
  }
}

void RunControlGUI::applyFersT0T1OutDisableAtStopToRunConfig() {
  if (!m_rc || !chkFersT0T1OutDisableAtStop) {
    return;
  }
  auto conf = std::const_pointer_cast<eudaq::Configuration>(
      m_rc->GetConfiguration());
  if (!conf) {
    return;
  }

  const QString cur_section =
      QString::fromStdString(conf->GetCurrentSectionName());
  const std::string enabled =
      chkFersT0T1OutDisableAtStop->isChecked() ? "1" : "0";
  for (const auto &conn : m_rc->GetActiveConnections()) {
    if (!conn || conn->GetType() != "Producer") {
      continue;
    }
    const QString producer = QString::fromStdString(conn->GetName());
    if (!producer.startsWith("my_fers")) {
      continue;
    }
    const std::string section = conn->GetType() + "." + conn->GetName();
    if (!conf->HasSection(section)) {
      continue;
    }
    conf->SetSection(section);
    conf->SetString("FERS_DISABLE_T0_ON_STOP", enabled);
    conf->SetString("FERS_DISABLE_T1_ON_STOP", enabled);
  }
  if (!cur_section.isEmpty()) {
    conf->SetSection(cur_section.toStdString());
  }
}

void RunControlGUI::on_btnInit_clicked(){
  showOperationState("Initiating", "purple");
  QString fers_config_path;
  if (m_fers_tab) {
    if (!m_fers_tab->saveConfig()) {
      updateInfos();
      return;
    }
    fers_config_path = m_fers_tab->configPath();
  }
  QString drs_config_path;
  if (m_drs_tab) {
    if (!m_drs_tab->saveConfig()) {
      updateInfos();
      return;
    }
    drs_config_path = m_drs_tab->configPath();
  }
  syncDeviceBoardCounts();
  QString conf_template_path;
  if (m_conf_tab) {
    if (!m_conf_tab->saveTemplate()) {
      updateInfos();
      return;
    }
    conf_template_path = m_conf_tab->templatePath();
    txtConfigFileName->setText(conf_template_path);
  }
  if (m_device_tab) {
    m_device_tab->setFersT0T1OutDisableAtStop(
        chkFersT0T1OutDisableAtStop->isChecked());
    if (!m_device_tab->prepareForInit(
            m_rc.get(), txtInitFileName, txtConfigFileName,
            conf_template_path, fers_config_path, drs_config_path)) {
      updateInfos();
      return;
    }
  }
  std::string settings = txtInitFileName->text().toStdString();
  if(!checkFile(QString::fromStdString(settings),QString::fromStdString("init file"))) {
      updateInfos();
      return;
  }
  if(m_rc){
    m_rc->ReadInitilizeFile(settings);
    applyOutputPathToInitConfig();
    m_rc->Initialise();
  }
  // connect to the log collector - based on RunControl.cc implemtation
  std::map<eudaq::ConnectionSPC, eudaq::StatusSPC> map_conn_status;
  if(m_rc)
    map_conn_status= m_rc->GetActiveConnectionStatusMap();
  for(auto &conn_status: map_conn_status) {
   if((conn_status.first->GetType()== "LogCollector" && conn_status.first->GetName() == "log")) {
       std::string server_addr = conn_status.second->GetTag("_SERVER");
       std::string conn_addr = conn_status.first->GetRemote();
       std::string log_server = conn_addr.substr(0, conn_addr.find_last_not_of("0123456789"))
               + ":"
               + server_addr.substr(server_addr.find_last_not_of("0123456789")+1);
       EUDAQ_LOG_CONNECT("RunControl","RC-GUI", log_server);
    }
  }

}

void RunControlGUI::on_btnTerminate_clicked(){
  close();
}

void RunControlGUI::on_btnConfig_clicked(){
  showOperationState("Configuring", "purple");
  QString fers_config_path;
  if (m_fers_tab) {
    if (!m_fers_tab->saveConfig()) {
      updateInfos();
      return;
    }
    fers_config_path = m_fers_tab->configPath();
  }
  QString drs_config_path;
  if (m_drs_tab) {
    if (!m_drs_tab->saveConfig()) {
      updateInfos();
      return;
    }
    drs_config_path = m_drs_tab->configPath();
  }
  syncDeviceBoardCounts();
  QString conf_template_path;
  if (m_conf_tab) {
    if (!m_conf_tab->saveTemplate()) {
      updateInfos();
      return;
    }
    conf_template_path = m_conf_tab->templatePath();
  }
  if (m_device_tab) {
    m_device_tab->setFersT0T1OutDisableAtStop(
        chkFersT0T1OutDisableAtStop->isChecked());
    if (!m_device_tab->prepareForConfig(
            txtInitFileName, txtConfigFileName, conf_template_path,
            fers_config_path, drs_config_path)) {
      updateInfos();
      return;
    }
  }

  std::string settings = txtConfigFileName->text().toStdString();
  if(txtConfigFileName->text().trimmed().isEmpty()){
    QMessageBox::warning(this, "Config",
                         "Run Init first to generate the runtime config file.");
    updateInfos();
    return;
  }
  if(!checkFile(QString::fromStdString(settings),QString::fromStdString("Config file")))
   {
     EUDAQ_ERROR(settings+" cannot be read");
      updateInfos();
      return;
  }
  if(m_rc){
    m_rc->ReadConfigureFile(settings);
    applyFersT0T1OutDisableAtStopToRunConfig();
    applyDrsPayloadModeToRunConfig();
    applyEventBuildModeToRunConfig();
    applyOutputPathToRunConfig();
    m_rc->Configure();
  }
  if(m_rc)
  {
  eudaq::ConfigurationSPC conf = m_rc->GetConfiguration();
  conf->SetSection("RunControl");
  std::string additionalDisplays = conf->Get("ADDITIONAL_DISPLAY_NUMBERS","");
  if(additionalDisplays!="")
    addAdditionalStatus(additionalDisplays);
  }
}

void RunControlGUI::showOperationState(const QString &state,
                                       const QString &color) {
  lblCurrent->setText(runStateHtml(state, color));
  lblCurrent->repaint();
  QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}

bool RunControlGUI::applyManualRunNumber(bool warn_if_empty){
  QString qs_next_run = txtNextRunNumber->text().trimmed();
  if(qs_next_run.isEmpty()){
    if(warn_if_empty)
      QMessageBox::information(this, "Run number", "Enter a run number first.");
    return !warn_if_empty;
  }

  bool succ = false;
  uint32_t run_n = qs_next_run.toUInt(&succ);
  if(!succ){
    QMessageBox::warning(this, "Invalid run number",
                         "Run number must be a non-negative integer.");
    return false;
  }

  if(m_rc)
    m_rc->SetRunN(run_n);
  m_run_n_qsettings = run_n;

  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2");
  settings.setValue("runnumber", m_run_n_qsettings);
  settings.endGroup();

  txtNextRunNumber->clear();
  if(m_str_label.count("RUN"))
    m_str_label.at("RUN")->setText(QString::number(run_n) + " (next run)");
  EUDAQ_INFO("RunControl GUI manually set next run number to "
             + std::to_string(run_n));
  return true;
}

void RunControlGUI::on_btnStart_clicked(){
  if(!applyManualRunNumber(false))
    return;
  applyEventBuildModeToRunConfig();
  applyFersTriggerStartStateToRunConfig();
  applyFersT0T1OutDisableAtStopToRunConfig();
  applyOutputPathToInitConfig();
  applyOutputPathToRunConfig();
  refreshConfiguredOutputTargets();
  requestFersTriggerSetEnabled(chkFersTriggerEnabled->isChecked());
  requestFersT0T1OutDisableAtStop(
      chkFersT0T1OutDisableAtStop->isChecked());
  if(m_save_config_at_run_start)
    store_config();
  if(m_rc)
    m_rc->StartRun();
}

void RunControlGUI::on_btnSetRunNumber_clicked(){
  applyManualRunNumber(true);
}

void RunControlGUI::on_txtNextRunNumber_returnPressed(){
  applyManualRunNumber(true);
}

void RunControlGUI::on_chkFersTriggerEnabled_toggled(bool checked) {
  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2");
  settings.setValue("fersTriggerEnabled", checked);
  settings.endGroup();
  requestFersTriggerSetEnabled(checked);
}

void RunControlGUI::on_chkFersT0T1OutDisableAtStop_toggled(bool checked) {
  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2");
  settings.setValue("fersT0T1OutDisableAtStop", checked);
  settings.endGroup();
  if (m_device_tab) {
    m_device_tab->setFersT0T1OutDisableAtStop(checked);
  }
  applyFersT0T1OutDisableAtStopToRunConfig();
  requestFersT0T1OutDisableAtStop(checked);
}

void RunControlGUI::on_btnStop_clicked() {
  if(m_rc)
    m_rc->StopRun();
    //update_infos();
}

void RunControlGUI::on_btnReset_clicked() {
  if(m_rc)
    m_rc->Reset();
}

void RunControlGUI::on_btnLog_clicked() {
    std::string msg = txtLogmsg->text().toStdString();
    EUDAQ_USER(msg);
}

void RunControlGUI::on_btnLoadDataPath_clicked() {
  QString usedpath = txtDataPath->text().trimmed();
  if (usedpath.isEmpty()) {
    usedpath = QDir::currentPath();
  }
  QString dirname = QFileDialog::getExistingDirectory(
      this, tr("Select Data Directory"), usedpath,
      QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
  if (!dirname.isNull()) {
    txtDataPath->setText(dirname);
  }
}

void RunControlGUI::DisplayTimer(){
  updateInfos();
  updateStatusDisplay();
}

eudaq::Status::State RunControlGUI::updateInfos(){
    std::map<eudaq::ConnectionSPC, eudaq::StatusSPC> map_conn_status;
    auto state = eudaq::Status::STATE_RUNNING;
    bool has_initiating = false;
    bool has_configuring = false;
    if(m_rc)
      map_conn_status= m_rc->GetActiveConnectionStatusMap();

    for(auto &conn_status_last: m_map_conn_status_last){
      if(!map_conn_status.count(conn_status_last.first)){
        m_model_conns.disconnected(conn_status_last.first);
        removeStatusDisplay(conn_status_last);
      }
    }
    for(auto &conn_status: map_conn_status){
      if(!m_map_conn_status_last.count(conn_status.first)){
        m_model_conns.newconnection(conn_status.first);
        if(! (conn_status.first->GetType()== "LogCollector"))
            addStatusDisplay(conn_status);
      }
      if(conn_status.first && conn_status.first->GetType() == "DataCollector"){
        addStatusDisplay(conn_status);
      }
    }
    if(map_conn_status.empty()){
      state = eudaq::Status::STATE_UNINIT;
    }
    else{
      state = eudaq::Status::STATE_RUNNING;
      for(auto &conn_status: map_conn_status){
        if(!conn_status.second)
      continue;
        auto state_conn = conn_status.second->GetState();
        state_conn < state ? state = eudaq::Status::State(state_conn) : state = state ;
        const QString message =
            QString::fromStdString(conn_status.second->GetMessage());
        if (message.compare("Initiating", Qt::CaseInsensitive) == 0 ||
            message.compare("Initialising", Qt::CaseInsensitive) == 0 ||
            message.compare("Initializing", Qt::CaseInsensitive) == 0) {
          has_initiating = true;
        } else if (message.compare("Configuring", Qt::CaseInsensitive) == 0) {
          has_configuring = true;
        }
        m_model_conns.SetStatus(conn_status.first, conn_status.second);
      }
    }

    bool have_fers_producer = false;
    QString latest_event_dump_path;
    QString fers_histogram_path;
    if (m_device_tab) {
      QMap<QString, CalvisionDeviceTab::FersReadback> fers_readbacks;
      QMap<QString, CalvisionDeviceTab::DrsReadback> drs_readbacks;
      std::map<int, CalvisionFersTab::HvReadback> fers_hv_readbacks;
      for (auto &conn_status : map_conn_status) {
        if (!conn_status.first || !conn_status.second ||
            conn_status.first->GetType() != "Producer") {
          continue;
        }
        const QString producer =
            QString::fromStdString(conn_status.first->GetName());
        const auto tags = conn_status.second->GetTags();
        auto get_tag = [&tags](const std::string &key) -> QString {
          const auto it = tags.find(key);
          return it == tags.end() ? QString() : QString::fromStdString(it->second);
        };

        if (producer.startsWith("my_fers")) {
          have_fers_producer = true;
          bool producer_index_ok = false;
          const int producer_index =
              producer.mid(QString("my_fers").size()).toInt(&producer_index_ok);

          CalvisionDeviceTab::FersReadback readback;
          readback.pid = get_tag("FERS_BRD0_PID");
          readback.model = get_tag("FERS_BRD0_MODEL");
          readback.fpga_fw = get_tag("FERS_BRD0_FPGA_FW_REV");
          readback.uc_fw = get_tag("FERS_BRD0_UC_FW_REV");
          readback.summary = get_tag("FERS_INFO");
          if (!readback.pid.isEmpty() || !readback.model.isEmpty() ||
              !readback.fpga_fw.isEmpty() || !readback.uc_fw.isEmpty() ||
              !readback.summary.isEmpty()) {
            fers_readbacks.insert(producer, readback);
          }
          if (producer_index_ok && producer_index >= 0) {
            CalvisionFersTab::HvReadback hv;
            hv.hv_set = get_tag("FERS_BRD0_HV_SET_V");
            hv.vmon = get_tag("FERS_BRD0_HV_VMON");
            hv.imon = get_tag("FERS_BRD0_HV_IMON");
            hv.det_temp = get_tag("FERS_BRD0_TEMP_DET");
            hv.fpga_temp = get_tag("FERS_BRD0_TEMP_FPGA");
            hv.board_temp = get_tag("FERS_BRD0_TEMP_BRD");
            hv.status = get_tag("FERS_BRD0_HV_STATUS");
            if (!hv.hv_set.isEmpty() || !hv.vmon.isEmpty() ||
                !hv.imon.isEmpty() || !hv.det_temp.isEmpty() ||
                !hv.fpga_temp.isEmpty() || !hv.board_temp.isEmpty() ||
                !hv.status.isEmpty()) {
              fers_hv_readbacks[producer_index] = hv;
            }
          }
        } else if (producer.startsWith("my_drs")) {
          CalvisionDeviceTab::DrsReadback readback;
          readback.serial = get_tag("DRS_BRD0_SERIAL");
          readback.model = get_tag("DRS_BRD0_MODEL");
          readback.roc_fw = get_tag("DRS_BRD0_ROC_FW_REV");
          readback.amc_fw = get_tag("DRS_BRD0_AMC_FW_REV");
          readback.summary = get_tag("DRS_INFO");
          if (!readback.serial.isEmpty() || !readback.model.isEmpty() ||
              !readback.roc_fw.isEmpty() || !readback.amc_fw.isEmpty() ||
              !readback.summary.isEmpty()) {
            drs_readbacks.insert(producer, readback);
          }
        }
      }
      m_device_tab->updateFersReadbacks(fers_readbacks);
      m_device_tab->updateDrsReadbacks(drs_readbacks);
      if (m_fers_tab) {
        m_fers_tab->updateHvReadbacks(fers_hv_readbacks);
      }
    }
    for (auto &conn_status : map_conn_status) {
      if (!conn_status.first || !conn_status.second ||
          conn_status.first->GetType() != "DataCollector") {
        continue;
      }
      const std::string path =
          conn_status.second->GetTag("LatestEventDumpPath");
      if (!path.empty()) {
        latest_event_dump_path = QString::fromStdString(path);
      }
      const std::string hist_path =
          conn_status.second->GetTag("FersHistogramPath");
      if (!hist_path.empty()) {
        fers_histogram_path = QString::fromStdString(hist_path);
      }
    }
    if (m_monitor_tab && !latest_event_dump_path.isEmpty()) {
      m_monitor_tab->setDumpPath(latest_event_dump_path);
    }
    if (m_monitor_tab && !fers_histogram_path.isEmpty()) {
      m_monitor_tab->setHistogramPath(fers_histogram_path);
    }
    if (m_fers_tab) {
      m_fers_tab->setHvMonitorUpdateEnabled(
          have_fers_producer && state != eudaq::Status::STATE_RUNNING);
      m_fers_tab->setHvControlsEnabled(
          have_fers_producer && state != eudaq::Status::STATE_RUNNING);
    }

    const bool confLoaded = QFileInfo(txtConfigFileName->text()).exists() &&
                            txtConfigFileName->text().endsWith(".conf");

    btnInit->setEnabled(state == eudaq::Status::STATE_UNINIT);
    btnConfig->setEnabled((state == eudaq::Status::STATE_UNCONF ||
               state == eudaq::Status::STATE_CONF ||
               state == eudaq::Status::STATE_STOPPED)&& confLoaded);
    comboDrsPayloadMode->setEnabled(state != eudaq::Status::STATE_RUNNING);
    comboEventBuildMode->setEnabled(state != eudaq::Status::STATE_RUNNING);
    btnStart->setEnabled(state == eudaq::Status::STATE_CONF || state == eudaq::Status::STATE_STOPPED);
    btnSetRunNumber->setEnabled(state != eudaq::Status::STATE_RUNNING);
    txtNextRunNumber->setEnabled(state != eudaq::Status::STATE_RUNNING);
    chkFersTriggerEnabled->setEnabled(true);
    chkFersT0T1OutDisableAtStop->setEnabled(true);
    btnStop->setEnabled(state == eudaq::Status::STATE_RUNNING);
    btnReset->setEnabled(state != eudaq::Status::STATE_RUNNING);
    btnTerminate->setEnabled(state != eudaq::Status::STATE_RUNNING);

    if (state != eudaq::Status::STATE_ERROR && has_initiating) {
      lblCurrent->setText(runStateHtml("Initiating", "purple"));
    } else if (state != eudaq::Status::STATE_ERROR && has_configuring) {
      lblCurrent->setText(runStateHtml("Configuring", "purple"));
    } else {
      lblCurrent->setText(m_map_state_str.at(state));
    }

    uint32_t run_n = m_rc ? m_rc->GetRunN() : m_run_n_qsettings;
    if(m_run_n_qsettings != run_n){
      m_run_n_qsettings = run_n;
      QSettings settings("Calvision", "coDAQ");
      settings.beginGroup("euRun2");
      settings.setValue("runnumber", m_run_n_qsettings);
      settings.endGroup();
    }
    if(m_rc&&m_str_label.count("RUN")){
      if(state == eudaq::Status::STATE_RUNNING){
        m_str_label.at("RUN")->setText(QString::number(run_n));
      } else {
        m_str_label.at("RUN")->setText(QString::number(run_n)+" (next run)");
      }
    }
    m_map_conn_status_last = map_conn_status;
    return state;
}

void RunControlGUI::closeEvent(QCloseEvent *event) {
  if (QMessageBox::question(this, "Quitting",
                "Terminate all connections and quit?",
                QMessageBox::Ok | QMessageBox::Cancel)
      == QMessageBox::Cancel){
    event->ignore();
  } else {
    m_timer_display.stop();

    QSettings settings("Calvision", "coDAQ");
    settings.beginGroup("euRun2");
    if(m_rc)
      settings.setValue("runnumber", m_rc->GetRunN());
    else
    settings.setValue("runnumber", m_run_n_qsettings);
    settings.setValue("size", size());
    settings.setValue("pos", pos());
    settings.setValue("lastDataPath", txtDataPath->text());
    settings.setValue("drsPayloadMode", comboDrsPayloadMode->currentData().toString());
    settings.setValue("eventBuildMode", comboEventBuildMode->currentData().toString());
    settings.setValue("fersTriggerEnabled", chkFersTriggerEnabled->isChecked());
    settings.setValue("fersT0T1OutDisableAtStop",
                      chkFersT0T1OutDisableAtStop->isChecked());
    settings.setValue("successexit", 1);
    settings.endGroup();
    if (m_device_tab) {
      m_device_tab->saveSettings();
    }
    if (m_conf_tab) {
      m_conf_tab->saveTemplate();
    }
    if (m_fers_tab) {
      m_fers_tab->saveConfig();
      m_fers_tab->saveSettings();
    }
    if (m_drs_tab) {
      m_drs_tab->saveConfig();
      m_drs_tab->saveSettings();
    }
    if (m_log_tab) {
      m_log_tab->shutdownCollector();
    }
    if(m_rc)
      m_rc->Terminate();
    if (m_device_tab) {
      m_device_tab->terminateOwnedProcesses();
    }
    event->accept();
  }
}

void RunControlGUI::Exec(){
  show();
  if(QApplication::instance())
    QApplication::instance()->exec();
  else
    std::cerr<<"ERROR: RUNContrlGUI::EXEC\n";
}


std::map<int, QString> RunControlGUI::m_map_state_str ={
    {eudaq::Status::STATE_UNINIT,
     "<font size=12 color='red'><b>Current State: Uninitialised </b></font>"},
    {eudaq::Status::STATE_UNCONF,
     "<font size=12 color='red'><b>Current State: Unconfigured </b></font>"},
    {eudaq::Status::STATE_CONF,
     "<font size=12 color='orange'><b>Current State: Configured </b></font>"},
    {eudaq::Status::STATE_STOPPED,
     "<font size=12 color='blue'><b>Current State: Stopped </b></font>"},
    {eudaq::Status::STATE_RUNNING,
     "<font size=12 color='green'><b>Current State: Running </b></font>"},
    {eudaq::Status::STATE_ERROR,
     "<font size=12 color='darkred'><b>Current State: Error </b></font>"}
};


void RunControlGUI::onCustomContextMenu(const QPoint &point)
{
    QModelIndex index = viewConn->indexAt(point);
    if(index.isValid()) {
    QMenu *contextMenu = new QMenu(viewConn);
    // load an eventually updated ini file
    if(m_rc){
    loadInitFile();
    }
    if(m_rc->GetInitConfiguration()){
    QAction *initialiseAction = new QAction("Initialise", this);
    connect(initialiseAction, &QAction::triggered, this, [this,index]() {m_rc->InitialiseSingleConnection(m_model_conns.getConnection(index));});
    contextMenu->addAction(initialiseAction);
    }

    // load an eventually updated config file
    if(m_rc){
    loadConfigFile();
    }
    if(m_rc->GetConfiguration()){
    QAction *configureAction = new QAction("Configure", this);
    connect(configureAction, &QAction::triggered, this, [this,index]() {m_rc->ConfigureSingleConnection(m_model_conns.getConnection(index));});
    contextMenu->addAction(configureAction);
    }

    QAction *startAction = new QAction("Start", this);
    connect(startAction, &QAction::triggered, this, [this,index]() {m_rc->StartSingleConnection(m_model_conns.getConnection(index));});
    contextMenu->addAction(startAction);

    QAction *stopAction = new QAction("Stop", this);
    connect(stopAction, &QAction::triggered, this, [this,index]() {m_rc->StopSingleConnection(m_model_conns.getConnection(index));});
    contextMenu->addAction(stopAction);

    QAction *resetAction = new QAction("Reset", this);
    connect(resetAction, &QAction::triggered, this, [this,index]() {m_rc->ResetSingleConnection(m_model_conns.getConnection(index));});
    contextMenu->addAction(resetAction);

    QAction *terminateAction = new QAction("Terminate", this);
    connect(terminateAction, &QAction::triggered, this, [this,index]() {m_rc->TerminateSingleConnection(m_model_conns.getConnection(index));});
    contextMenu->addAction(terminateAction);

    contextMenu->exec(viewConn->viewport()->mapToGlobal(point));
    }

}


bool RunControlGUI::loadInitFile() {
  std::string settings = txtInitFileName->text().toStdString();
  QFileInfo check_file(txtInitFileName->text());
  if(!check_file.exists() || !check_file.isFile()){
    QMessageBox::warning(NULL, "ERROR", "Init file does not exist.");
    return false;
  }
  if(m_rc){
    m_rc->ReadInitilizeFile(settings);
  }
  return true;
}

bool RunControlGUI::loadConfigFile() {
  std::string settings = txtConfigFileName->text().toStdString();
  QFileInfo check_file(txtConfigFileName->text());
  if(!check_file.exists() || !check_file.isFile()){
    QMessageBox::warning(NULL, "ERROR", "Config file does not exist.");
    return false;
  }
  if(m_rc){
    m_rc->ReadConfigureFile(settings);
    applyFersT0T1OutDisableAtStopToRunConfig();
    applyDrsPayloadModeToRunConfig();
  }
  return true;
}

bool RunControlGUI::addStatusDisplay(std::pair<eudaq::ConnectionSPC, eudaq::StatusSPC> connection) {
    if(!connection.first)
      return false;
    if(connection.first->GetType() == "DataCollector") {
      const QString connection_name =
          QString::fromStdString(connection.first->GetName());
      for(const auto &tag: kBuilderStatusTags) {
        addToGrid(connection_name + ":" + tag.tag, tag.label);
      }
    }
    return true;
}

bool RunControlGUI::removeStatusDisplay(std::pair<eudaq::ConnectionSPC, eudaq::StatusSPC> connection) {
    if(!connection.first)
      return false;
    const QString prefix =
        QString::fromStdString(connection.first->GetName()) + ":";
    QStringList object_names;
    for(const auto &label: m_str_label) {
      if(label.first.startsWith(prefix)) {
        object_names << label.first;
      }
    }

    for(const QString &object_name: object_names) {
      const QString value_name = "val_" + object_name;
      for(int idx = grpGrid->count() - 1; idx >= 0; --idx) {
        QLayoutItem *item = grpGrid->itemAt(idx);
        QLabel *label = item ? dynamic_cast<QLabel *>(item->widget()) : nullptr;
        if(label && (label->objectName() == object_name ||
                     label->objectName() == value_name)) {
          grpGrid->removeWidget(label);
          delete label;
        }
      }
      m_map_label_str.erase(object_name);
      m_str_label.erase(object_name);
    }
    return true;
}
bool RunControlGUI::addToGrid(const QString & objectName, QString displayedName) {

    if(m_str_label.count(objectName)==1) {
        //QMessageBox::warning(NULL,"ERROR - Status display","Duplicating display entry request: "+objectName);
        return false;
    }
    if(displayedName=="")
        displayedName = objectName;
    QLabel *lblname = new QLabel(grpStatus);
    lblname->setObjectName(objectName);
    lblname->setText(displayedName+": ");
    QLabel *lblvalue = new QLabel(grpStatus);
    lblvalue->setObjectName("val_"+objectName);
    lblvalue->setText("--");

    int colPos = 0, rowPos = 0;
    if( 2* (m_str_label.size()+1) < grpGrid->rowCount() * grpGrid->columnCount() ) {
        colPos = m_display_col;
        rowPos = m_display_row;
        if (++m_display_col >= kStatusPairsPerRow) {
            ++m_display_row;
            m_display_col = 0;
        }
    }
    else {
        colPos = m_display_col;
        rowPos = m_display_row;
        if (++m_display_col >= kStatusPairsPerRow){
            ++m_display_row;
            m_display_col = 0;
        }
    }
    m_map_label_str.insert(std::pair<QString, QString>(objectName,objectName+": "));
    m_str_label.insert(std::pair<QString, QLabel*>(objectName, lblvalue));
    grpGrid->addWidget(lblname, rowPos, colPos * 2);
    grpGrid->addWidget(lblvalue, rowPos, colPos * 2 + 1);
    return true;
}
/**
 * @brief RunControlGUI::updateStatusDisplay
 * @return true if success, false otherwise (cannot happen currently)
 */
bool RunControlGUI::updateStatusDisplay() {
    auto map_conn_status = m_map_conn_status_last;
    if(m_rc)
      map_conn_status = m_rc->GetActiveConnectionStatusMap();

    auto it = map_conn_status.begin();
    while(it!=map_conn_status.end()) {
        // elements might not be existing at startup/beeing asynchronously changed
        if(it->first && it->second) {
            auto labelit = m_str_label.begin();
            while(labelit!=m_str_label.end()) {
                const std::string label_key = labelit->first.toStdString();
                const size_t sep = label_key.find(":");
                if(sep == std::string::npos){
                    ++labelit;
                    continue;
                }
                std::string labelname = label_key.substr(0, sep);
                std::string displayedItem = label_key.substr(sep + 1);
                const std::string conn_name = it->first->GetName();
                const std::string conn_full_name =
                    it->first->GetType() + "." + it->first->GetName();
                if(conn_name==labelname || conn_full_name==labelname) {
                    auto tags = it->second->GetTags();
                    const auto tag = tags.find(displayedItem);
                    if(tag == tags.end()){
                        labelit->second->setText("--");
                    }else if(displayedItem=="EventN"){
                        labelit->second->setText(QString::fromStdString(tag->second+" Events"));
                    }else if(displayedItem=="Freq. (avg.) [kHz]"){
                        labelit->second->setText(QString::fromStdString(tag->second+" kHz"));
                    }else{
                        labelit->second->setText(QString::fromStdString(tag->second));
                    }
                }
                labelit++;
            }
        }
        it++;
    }
       return true;
}

bool RunControlGUI::addAdditionalStatus(std::string info) {
    std::vector<std::string> results = eudaq::splitString(info,',');
    if(results.size()%2!=0) {
        QMessageBox::warning(NULL,"ERROR","Additional Status Display inputs are not correctly formatted - please check");
       return false;
    } else {
        for(auto c = 0; c < results.size();c+=2) {
            // check if the connection exists, otherwise do not display
            auto it = m_map_conn_status_last.begin();
            bool found = false;
            while(it != m_map_conn_status_last.end()) {
                if(it->first && it->first->GetName()==results.at(c)){
                    addToGrid(QString::fromStdString(results.at(c)+":"+results.at(c+1)));
                    found = true;
                }
                it++;
            }
            if(!found) {
                QMessageBox::warning(NULL,"ERROR",QString::fromStdString("Element \""+results.at(c)+ "\" is not connected"));
                return false;
            }
        }
    }
    return true;
}

bool RunControlGUI::checkFile(QString file, QString usecase)
{
    QFileInfo check_file(file);
    if(!check_file.exists() || !check_file.isFile()){
      QMessageBox::warning(NULL, "ERROR",QString(usecase + " file does not exist."));
      return false;
    }
    else
        return true;
}

void RunControlGUI::store_config()
{
    if(!m_rc)
        return;
    uint32_t run_n = m_rc->GetRunN();
    QString run_dir = getRunDirectory(run_n);
    ensureDirectoryExists(run_dir);
    QString run_tag = QString::fromStdString(eudaq::to_string(run_n, 3));

    eudaq::ConfigurationSPC run_conf = m_rc->GetConfiguration();
    if (run_conf) {
      const std::string original_section = run_conf->GetCurrentSectionName();
      for (const auto &conn : m_rc->GetActiveConnections()) {
        if (!conn || conn->GetType() != "Producer") {
          continue;
        }
        const std::string section = conn->GetType() + "." + conn->GetName();
        if (!run_conf->HasSection(section)) {
          continue;
        }
        run_conf->SetSection(section);

        QString family;
        std::string config_key;
        std::string lower_name = conn->GetName();
        std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
                       [](unsigned char ch) {
                         return static_cast<char>(std::tolower(ch));
                       });
        if (lower_name.find("drs") != std::string::npos) {
          family = "drs";
          config_key = "DRS_CONF_FILE";
        } else if (lower_name.find("fers") != std::string::npos) {
          family = "fers";
          config_key = "FERS_CONF_FILE";
        } else {
          continue;
        }

        const QString source_path = QString::fromStdString(
            run_conf->Get(config_key, std::string())).trimmed();
        if (source_path.isEmpty()) {
          EUDAQ_THROW("Missing " + config_key + " for active producer "
                      + conn->GetName());
        }
        const QString destination_path = QDir(run_dir).filePath(
            hardwareConfigArchiveName(
                QString::fromStdString(conn->GetName()), family));
        copyHardwareConfig(source_path, destination_path);
        EUDAQ_INFO("Archived " + family.toStdString()
                   + " hardware configuration for " + conn->GetName()
                   + " from " + source_path.toStdString()
                   + " to " + destination_path.toStdString());
      }
      if (!original_section.empty()) {
        run_conf->SetSection(original_section);
      }
    }

    saveConfigurationSnapshot(QDir(run_dir).filePath("init_run" + run_tag + ".ini"),
                              m_rc->GetInitConfiguration());
    saveConfigurationSnapshot(QDir(run_dir).filePath("config_run" + run_tag + ".conf"),
                              run_conf);
}

void RunControlGUI::on_checkBox_stateChanged(int arg1)
{
m_save_config_at_run_start = arg1;
}

QString RunControlGUI::getSelectedDataPath() const {
  QString data_path = txtDataPath->text().trimmed();
  if (data_path.isEmpty()) {
    data_path = QDir::currentPath();
  } else if (data_path == "~") {
    data_path = QDir::homePath();
  } else if (data_path.startsWith("~/")) {
    data_path = QDir::homePath() + data_path.mid(1);
  }
  return QDir(data_path).absolutePath();
}

QString RunControlGUI::getRunDirectory(uint32_t run_n) const {
  QString run_folder =
      QString::fromStdString(std::string(eudaq::FileNamer("run$3R").Set('R', run_n)));
  return QDir(getSelectedDataPath()).filePath(run_folder);
}

void RunControlGUI::ensureDirectoryExists(const QString &path) const {
  if (!QDir().mkpath(path)) {
    EUDAQ_THROW("Unable to create directory: " + path.toStdString());
  }
}

void RunControlGUI::applyOutputPathToInitConfig() {
  if (!m_rc) {
    return;
  }
  auto conf = std::const_pointer_cast<eudaq::Configuration>(m_rc->GetInitConfiguration());
  if (!conf) {
    return;
  }
  const QString base_dir = getSelectedDataPath();
  const QString run_dir_pattern = "run$3R";
  const QString cur_section = QString::fromStdString(conf->GetCurrentSectionName());
  auto active_connections = m_rc->GetActiveConnections();
  for (const auto &conn : active_connections) {
    if (!conn || conn->GetType() != "LogCollector") {
      continue;
    }
    const std::string section = conn->GetType() + "." + conn->GetName();
    conf->SetSection(section);
    QString file_name =
        patternFileName(conf->Get("EULOG_GUI_LOG_FILE_PATTERN",
                                  conf->Get("FILE_PATTERN", "EULog_$4R_$12D.log")),
                        "EULog_$4R_$12D.log");
    QString full_pattern = QDir(base_dir).filePath(run_dir_pattern + "/" + file_name);
    conf->SetString("EULOG_GUI_LOG_FILE_PATTERN", full_pattern.toStdString());
    conf->SetString("FILE_PATTERN", full_pattern.toStdString());
  }
  if (!cur_section.isEmpty()) {
    conf->SetSection(cur_section.toStdString());
  }
}

void RunControlGUI::applyOutputPathToRunConfig() {
  if (!m_rc) {
    return;
  }
  auto conf = std::const_pointer_cast<eudaq::Configuration>(m_rc->GetConfiguration());
  if (!conf) {
    return;
  }
  const QString base_dir = getSelectedDataPath();
  const QString run_dir_pattern = "run$3R";
  const QString cur_section = QString::fromStdString(conf->GetCurrentSectionName());
  auto active_connections = m_rc->GetActiveConnections();
  for (const auto &conn : active_connections) {
    if (!conn) {
      continue;
    }
    const std::string section = conn->GetType() + "." + conn->GetName();
    if (conn->GetType() == "DataCollector") {
      conf->SetSection(section);
      QString file_name =
          patternFileName(conf->Get("EUDAQ_FW_PATTERN", "run$3R$X"), "run$3R$X");
      QString full_pattern = QDir(base_dir).filePath(run_dir_pattern + "/" + file_name);
      conf->SetString("EUDAQ_FW_PATTERN", full_pattern.toStdString());
      const QString configured_dump =
          QString::fromStdString(conf->Get("FERS_LATEST_EVENT_DUMP_FILE",
                                           std::string()));
      if (configured_dump.trimmed().isEmpty() ||
          !QFileInfo(configured_dump).isAbsolute()) {
        QString dump_name =
            patternFileName(configured_dump.toStdString(), "latest_event.raw");
        QString dump_path =
            QDir(base_dir).filePath(run_dir_pattern + "/" + dump_name);
        conf->SetString("FERS_LATEST_EVENT_DUMP_FILE",
                        dump_path.toStdString());
      }
      const QString configured_histogram =
          QString::fromStdString(conf->Get("FERS_HISTOGRAM_FILE",
                                           std::string()));
      if (configured_histogram.trimmed().isEmpty() ||
          !QFileInfo(configured_histogram).isAbsolute()) {
        QString histogram_name =
            patternFileName(configured_histogram.toStdString(),
                            "fers_histograms.bin");
        QString histogram_path =
            QDir(base_dir).filePath(run_dir_pattern + "/" + histogram_name);
        conf->SetString("FERS_HISTOGRAM_FILE",
                        histogram_path.toStdString());
      }
    } else if (conn->GetType() == "LogCollector") {
      conf->SetSection(section);
      QString file_name =
          patternFileName(conf->Get("EULOG_GUI_LOG_FILE_PATTERN",
                                    conf->Get("FILE_PATTERN", "EULog_$4R_$12D.log")),
                          "EULog_$4R_$12D.log");
      QString full_pattern = QDir(base_dir).filePath(run_dir_pattern + "/" + file_name);
      conf->SetString("EULOG_GUI_LOG_FILE_PATTERN", full_pattern.toStdString());
      conf->SetString("FILE_PATTERN", full_pattern.toStdString());
    } else if (conn->GetType() == "Producer") {
      std::string name = conn->GetName();
      std::string lower_name = name;
      std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
                     [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
      if (lower_name.find("drs") != std::string::npos) {
        conf->SetSection(section);
        const QString correction_dir =
            QDir(base_dir).filePath(run_dir_pattern + "/drs_correction");
        conf->SetString("DRS_CORRECTION_TABLE_DIR",
                        correction_dir.toStdString());
      }
    }
  }
  conf->SetSection("RunControl");
  conf->SetString("config_log_path", (base_dir + "/").toStdString());
  if (!cur_section.isEmpty()) {
    conf->SetSection(cur_section.toStdString());
  }
}

void RunControlGUI::applyDrsPayloadModeToRunConfig() {
  if (!m_rc) {
    return;
  }
  auto conf = std::const_pointer_cast<eudaq::Configuration>(m_rc->GetConfiguration());
  if (!conf) {
    return;
  }

  QString mode = comboDrsPayloadMode->currentData().toString().toLower();
  if (mode.isEmpty()) {
    mode = "decoded";
  }
  const QString cur_section = QString::fromStdString(conf->GetCurrentSectionName());
  auto active_connections = m_rc->GetActiveConnections();
  for (const auto &conn : active_connections) {
    if (!conn || conn->GetType() != "Producer") {
      continue;
    }
    std::string name = conn->GetName();
    std::string lower_name = name;
    std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (lower_name.find("drs") == std::string::npos) {
      continue;
    }
    const std::string section = conn->GetType() + "." + name;
    if (!conf->HasSection(section)) {
      continue;
    }
    conf->SetSection(section);
    conf->SetString("DRS_PAYLOAD_MODE", mode.toStdString());
    conf->SetString("DRS_BASELINE_CORR", "1");
  }
  if (!cur_section.isEmpty()) {
    conf->SetSection(cur_section.toStdString());
  }

  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2");
  settings.setValue("drsPayloadMode", mode);
  settings.endGroup();
}

void RunControlGUI::applyEventBuildModeToRunConfig() {
  if (!m_rc) {
    return;
  }
  auto conf =
      std::const_pointer_cast<eudaq::Configuration>(m_rc->GetConfiguration());
  if (!conf) {
    return;
  }

  QString mode = comboEventBuildMode->currentData().toString().toLower();
  if (mode != "none") {
    mode = "built";
  }
  const bool build_events = mode == "built";

  const QString cur_section =
      QString::fromStdString(conf->GetCurrentSectionName());
  for (const auto &conn : m_rc->GetActiveConnections()) {
    if (!conn || conn->GetType() != "DataCollector") {
      continue;
    }
    const std::string section = conn->GetType() + "." + conn->GetName();
    if (!conf->HasSection(section)) {
      continue;
    }
    conf->SetSection(section);
    conf->SetString("FERS_PARALLEL_EVENT_BUILDER",
                    build_events ? "1" : "0");
    conf->SetString("FERS_ENABLE_EVENT_SYNC", build_events ? "1" : "0");
  }
  if (!cur_section.isEmpty()) {
    conf->SetSection(cur_section.toStdString());
  }

  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2");
  settings.setValue("eventBuildMode", mode);
  settings.endGroup();
}

void RunControlGUI::refreshConfiguredOutputTargets() {
  if (!m_rc) {
    return;
  }
  std::vector<eudaq::ConnectionSPC> targets;
  auto map_conn_status = m_rc->GetActiveConnectionStatusMap();
  for (const auto &conn_status : map_conn_status) {
    if (!conn_status.first || !conn_status.second) {
      continue;
    }
    const auto &conn = conn_status.first;
    const auto state = conn_status.second->GetState();
    if ((conn->GetType() == "DataCollector" || conn->GetType() == "LogCollector") &&
        (state == eudaq::Status::STATE_CONF || state == eudaq::Status::STATE_STOPPED)) {
      m_rc->ConfigureSingleConnection(conn);
      targets.push_back(conn);
    }
  }
  if (targets.empty()) {
    return;
  }
  auto deadline = QDateTime::currentDateTime().addSecs(5);
  while (QDateTime::currentDateTime() < deadline) {
    bool all_ready = true;
    auto current_status = m_rc->GetActiveConnectionStatusMap();
    for (const auto &conn : targets) {
      auto it = current_status.find(conn);
      if (it == current_status.end() || !it->second) {
        all_ready = false;
        break;
      }
      auto state = it->second->GetState();
      if (state == eudaq::Status::STATE_ERROR) {
        return;
      }
      if (state != eudaq::Status::STATE_CONF) {
        all_ready = false;
        break;
      }
    }
    if (all_ready) {
      return;
    }
    QApplication::processEvents();
    eudaq::mSleep(50);
  }
}

void RunControlGUI::saveConfigurationSnapshot(const QString &path,
                                              eudaq::ConfigurationSPC conf) const {
  if (!conf) {
    return;
  }
  QFileInfo info(path);
  ensureDirectoryExists(info.dir().absolutePath());
  std::ofstream out(path.toStdString());
  if (!out.is_open()) {
    EUDAQ_THROW("Unable to open configuration snapshot: " + path.toStdString());
  }
  conf->Save(out);
}
