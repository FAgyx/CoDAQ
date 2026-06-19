#include "CalvisionLogTab.hh"

#include "Colours.hh"
#include "eudaq/BufferSerializer.hh"
#include "eudaq/FileNamer.hh"
#include "eudaq/Logger.hh"
#include "eudaq/Utils.hh"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemDelegate>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPainter>
#include <QPushButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <sstream>

class LogTabItemDelegate : public QItemDelegate {
public:
  explicit LogTabItemDelegate(LogCollectorModel *model)
      : QItemDelegate(nullptr), m_model(model) {
  }

private:
  void paint(QPainter *painter,
             const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    if (m_model && index.isValid()) {
      const int level = m_model->GetLevel(index);
      const int n_colours = static_cast<int>(
          sizeof(level_colours) / sizeof(level_colours[0]));
      if (level >= 0 && level < n_colours) {
        painter->fillRect(option.rect, QBrush(level_colours[level]));
      }
    }
    QItemDelegate::paint(painter, option, index);
  }

  LogCollectorModel *m_model;
};

CalvisionLogTab::CalvisionLogTab(const std::string &name,
                                 const std::string &runcontrol,
                                 QWidget *parent)
    : QWidget(parent),
      eudaq::CommandReceiver("LogCollector", name, runcontrol),
      m_level(nullptr),
      m_from(nullptr),
      m_search(nullptr),
      m_view(nullptr),
      m_status(nullptr),
      m_delegate(new LogTabItemDelegate(&m_model)),
      m_log_thread_exit(false),
      m_started(false),
      m_file_pattern("EULog_$4R_$12D.log") {
  registerMetaTypes();
  setupUi();
  connect(this, &CalvisionLogTab::receivedLogMessage,
          this, &CalvisionLogTab::addMessage,
          Qt::QueuedConnection);
}

CalvisionLogTab::~CalvisionLogTab() {
  shutdownCollector();
}

void CalvisionLogTab::registerMetaTypes() {
  static bool registered = false;
  if (!registered) {
    qRegisterMetaType<QModelIndex>("QModelIndex");
    qRegisterMetaType<eudaq::LogMessage>("eudaq::LogMessage");
    registered = true;
  }
}

void CalvisionLogTab::setupUi() {
  auto layout = new QVBoxLayout(this);
  auto controls = new QHBoxLayout();

  auto level_layout = new QVBoxLayout();
  level_layout->addWidget(new QLabel("Level:", this));
  m_level = new QComboBox(this);
  int level = 0;
  for (;;) {
    std::string text = eudaq::Status::Level2String(level);
    if (text.empty()) {
      break;
    }
    text = eudaq::to_string(level) + "-" + text;
    m_level->addItem(QString::fromStdString(text));
    ++level;
  }
  level_layout->addWidget(m_level);
  controls->addLayout(level_layout);

  auto from_layout = new QVBoxLayout();
  from_layout->addWidget(new QLabel("From:", this));
  m_from = new QComboBox(this);
  m_from->addItem("All");
  m_from->addItem("RunControl");
  m_from->addItem("DataCollector");
  m_from->addItem("LogCollector");
  m_from->addItem("Monitor.*");
  m_from->addItem("Producer.*");
  from_layout->addWidget(m_from);
  controls->addLayout(from_layout);

  auto search_layout = new QVBoxLayout();
  search_layout->addWidget(new QLabel("Search:", this));
  m_search = new QLineEdit(this);
  m_search->setPlaceholderText("Wildcard search");
  search_layout->addWidget(m_search);
  controls->addLayout(search_layout, 1);

  controls->addStretch(1);
  layout->addLayout(controls);

  m_view = new QTreeView(this);
  m_view->setModel(&m_model);
  m_view->setItemDelegate(m_delegate.get());
  m_view->setRootIsDecorated(false);
  m_view->setSortingEnabled(true);
  m_view->setAllColumnsShowFocus(true);
  m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  for (int i = 0; i < LogMessage::NumColumns(); ++i) {
    const int width = LogMessage::ColumnWidth(i);
    if (width >= 0) {
      m_view->setColumnWidth(i, width);
    }
  }
  layout->addWidget(m_view, 1);

  m_status = new QLabel("Embedded LogCollector is waiting for RunControl.", this);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);

  connect(m_level,
          static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged),
          this, &CalvisionLogTab::updateDisplayLevel);
  connect(m_from,
          static_cast<void (QComboBox::*)(const QString&)>(
              &QComboBox::currentIndexChanged),
          this, &CalvisionLogTab::updateDisplaySource);
  connect(m_search, &QLineEdit::editingFinished,
          this, &CalvisionLogTab::updateSearch);
  connect(m_view, &QTreeView::activated,
          this, &CalvisionLogTab::showMessageDetails);
}

void CalvisionLogTab::startCollector() {
  if (m_started) {
    return;
  }
  try {
    startLogServer();
    Connect();
    m_started = true;
    const QString server =
        m_log_server
            ? QString::fromStdString(m_log_server->ConnectionString())
            : QString();
    setStatusText("Embedded LogCollector connected. Log server: " + server);
  } catch (const std::exception &e) {
    setStatusText("Embedded LogCollector startup failed: " +
                  QString::fromLocal8Bit(e.what()));
  }
}

void CalvisionLogTab::shutdownCollector() {
  if (m_started && IsConnected()) {
    Disconnect();
    return;
  }
  if (m_log_file.is_open()) {
    m_log_file.flush();
    m_log_file.close();
  }
  closeLogServer();
  m_started = false;
}

void CalvisionLogTab::startLogServer() {
  if (m_log_server) {
    return;
  }
  m_log_thread_exit = false;
  m_log_server.reset(eudaq::TransportServer::CreateServer("tcp://0"));
  m_log_server->SetCallback(
      eudaq::TransportCallback(this, &CalvisionLogTab::logHandler));
  SetStatusTag("_SERVER", m_log_server->ConnectionString());
  m_log_thread = std::thread(&CalvisionLogTab::logThread, this);
}

void CalvisionLogTab::closeLogServer() {
  m_log_thread_exit = true;
  if (m_log_thread.joinable()) {
    m_log_thread.join();
  }
  m_log_server.reset();
}

void CalvisionLogTab::logThread() {
  try {
    while (!m_log_thread_exit && m_log_server) {
      m_log_server->Process(100000);
    }
  } catch (const std::exception &e) {
    std::cerr << "Embedded LogCollector thread error: "
              << e.what() << std::endl;
  } catch (...) {
    std::cerr << "Embedded LogCollector thread error: unknown exception"
              << std::endl;
  }
}

void CalvisionLogTab::logHandler(eudaq::TransportEvent &ev) {
  auto con = ev.id;
  switch (ev.etype) {
  case eudaq::TransportEvent::CONNECT:
    m_log_server->SendPacket("OK EUDAQ LOG LogCollector", *con, true);
    break;
  case eudaq::TransportEvent::DISCONNECT:
    break;
  case eudaq::TransportEvent::RECEIVE:
    if (con->GetState() == 0) {
      do {
        size_t i0 = 0;
        size_t i1 = ev.packet.find(' ');
        if (i1 == std::string::npos)
          break;
        std::string part(ev.packet, i0, i1);
        if (part != "OK")
          break;
        i0 = i1 + 1;
        i1 = ev.packet.find(' ', i0);
        if (i1 == std::string::npos)
          break;
        part = std::string(ev.packet, i0, i1 - i0);
        if (part != "EUDAQ")
          break;
        i0 = i1 + 1;
        i1 = ev.packet.find(' ', i0);
        if (i1 == std::string::npos)
          break;
        part = std::string(ev.packet, i0, i1 - i0);
        if (part != "LOG")
          break;
        i0 = i1 + 1;
        i1 = ev.packet.find(' ', i0);
        part = std::string(ev.packet, i0, i1 - i0);
        con->SetType(part);
        i0 = i1 + 1;
        i1 = ev.packet.find(' ', i0);
        part = std::string(ev.packet, i0, i1 - i0);
        con->SetName(part);
      } while (false);
      m_log_server->SendPacket("OK", *con, true);
      con->SetState(1);
      const std::string type = con->GetType();
      const std::string name = con->GetName();
      QMetaObject::invokeMethod(this, [this, type, name]() {
        addSender(type, name);
      }, Qt::QueuedConnection);
    } else {
      eudaq::BufferSerializer ser(ev.packet.begin(), ev.packet.end());
      std::string src = con->GetType();
      if (!con->GetName().empty()) {
        src += "." + con->GetName();
      }
      eudaq::LogMessage message(ser);
      message.SetSender(src);
      receiveLogMessage(message);
    }
    break;
  default:
    break;
  }
}

void CalvisionLogTab::OnInitialise() {
  updateFilePatternFromInit();
  if (m_log_file.is_open()) {
    m_log_file.close();
  }
  eudaq::CommandReceiver::OnInitialise();
}

void CalvisionLogTab::OnConfigure() {
  updateFilePatternFromConfig();
  eudaq::CommandReceiver::OnConfigure();
}

void CalvisionLogTab::OnStartRun() {
  openRunLogFile();
  eudaq::CommandReceiver::OnStartRun();
}

void CalvisionLogTab::OnStopRun() {
  eudaq::CommandReceiver::OnStopRun();
  if (m_log_file.is_open()) {
    m_log_file.flush();
    m_log_file.close();
  }
}

void CalvisionLogTab::OnTerminate() {
  if (m_log_file.is_open()) {
    m_log_file.flush();
    m_log_file.close();
  }
  closeLogServer();
  m_started = false;
  eudaq::CommandReceiver::OnTerminate();
}

void CalvisionLogTab::OnReset() {
  if (m_log_file.is_open()) {
    m_log_file.flush();
    m_log_file.close();
  }
  eudaq::CommandReceiver::OnReset();
}

void CalvisionLogTab::updateFilePatternFromInit() {
  auto ini = GetInitConfiguration();
  if (ini) {
    m_file_pattern = ini->Get("EULOG_GUI_LOG_FILE_PATTERN",
                              ini->Get("FILE_PATTERN", m_file_pattern));
  }
}

void CalvisionLogTab::updateFilePatternFromConfig() {
  auto conf = GetConfiguration();
  if (conf) {
    m_file_pattern = conf->Get("EULOG_GUI_LOG_FILE_PATTERN",
                               conf->Get("FILE_PATTERN", m_file_pattern));
  }
}

void CalvisionLogTab::openRunLogFile() {
  if (m_log_file.is_open()) {
    m_log_file.close();
  }
  std::time_t time_now = std::time(nullptr);
  char time_buff[13];
  time_buff[12] = 0;
  std::strftime(time_buff, sizeof(time_buff),
                "%y%m%d%H%M%S", std::localtime(&time_now));
  const std::string file_name =
      eudaq::FileNamer(m_file_pattern)
          .Set('D', std::string(time_buff))
          .Set('R', GetRunNumber());
  std::filesystem::path file_path(file_name);
  if (!file_path.parent_path().empty()) {
    std::filesystem::create_directories(file_path.parent_path());
  }
  m_log_file.open(file_name.c_str(), std::ios_base::app);
  if (m_log_file.is_open()) {
    m_log_file << "\n*** LogCollector started run " << GetRunNumber()
               << " at " << time_now << " ***" << std::endl;
    setStatusText("Writing run log: " + QString::fromStdString(file_name));
  } else {
    setStatusText("Could not open run log: " +
                  QString::fromStdString(file_name));
  }
}

void CalvisionLogTab::receiveLogMessage(const eudaq::LogMessage &msg) {
  if (m_log_file.is_open()) {
    m_log_file << msg << std::endl;
  }
  emit receivedLogMessage(msg);
}

void CalvisionLogTab::addSender(const std::string &type,
                                const std::string &name) {
  if (!m_from) {
    return;
  }
  const QString sender = QString::fromStdString(
      name.empty() ? type : type + "." + name);
  const QString wildcard = QString::fromStdString(type + ".*");
  if (m_from->findText(sender) >= 0) {
    return;
  }
  if (!name.empty() && m_from->findText(wildcard) < 0) {
    m_from->addItem(wildcard);
  }
  if (!sender.isEmpty()) {
    m_from->addItem(sender);
  }
}

void CalvisionLogTab::addMessage(const eudaq::LogMessage &msg) {
  QModelIndex pos = m_model.AddMessage(LogMessage(msg));
  if (pos.isValid()) {
    m_view->scrollTo(pos);
  }
}

void CalvisionLogTab::updateDisplayLevel(int index) {
  m_model.SetDisplayLevel(index);
}

void CalvisionLogTab::updateDisplaySource(const QString &text) {
  std::string type = text.toStdString();
  std::string name;
  const size_t dot = type.find('.');
  if (dot != std::string::npos) {
    name = type.substr(dot + 1);
    type = type.substr(0, dot);
  }
  m_model.SetDisplayNames(type, name);
}

void CalvisionLogTab::updateSearch() {
  m_model.SetSearch(m_search->displayText().toStdString());
}

void CalvisionLogTab::showMessageDetails(const QModelIndex &index) {
  if (!index.isValid()) {
    return;
  }
  const LogMessage &msg = m_model.GetMessage(index.row());
  auto dialog = new QDialog(this);
  dialog->setAttribute(Qt::WA_DeleteOnClose, true);
  dialog->setWindowTitle("Log Message");
  auto layout = new QVBoxLayout(dialog);
  auto tree = new QTreeWidget(dialog);
  tree->setColumnCount(3);
  tree->setHeaderLabels({"Field", "Full", "Short"});
  for (int i = 0; i < LogMessage::NumColumns(); ++i) {
    auto item = new QTreeWidgetItem(tree);
    item->setText(0, LogMessage::ColumnName(i));
    item->setText(1, QString::fromStdString(msg.Text(i)));
    item->setText(2, msg[i]);
  }
  tree->header()->setStretchLastSection(true);
  layout->addWidget(tree);
  auto close = new QPushButton("Close", dialog);
  connect(close, &QPushButton::clicked, dialog, &QDialog::close);
  layout->addWidget(close);
  dialog->resize(760, 360);
  dialog->show();
}

void CalvisionLogTab::setStatusText(const QString &text) {
  if (m_status) {
    m_status->setText(text);
  }
}
