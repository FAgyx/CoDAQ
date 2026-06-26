#include "CalvisionConfTab.hh"

#include <algorithm>
#include <map>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QLayoutItem>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSettings>
#include <QStringList>
#include <QTextStream>
#include <QVBoxLayout>

namespace {
QString internalConfTemplatePath() {
  return QDir::temp().filePath(
      QString("codaq_conf_%1.conf")
          .arg(QCoreApplication::applicationPid()));
}

QString lastRuntimeConfigurationPath() {
  const QString root =
      QString::fromLocal8Bit(qgetenv("CODAQ_ROOT")).trimmed();
  if (!root.isEmpty()) {
    return QDir(root).absoluteFilePath("codaq_last.conf");
  }

  const QString cwd = QDir::currentPath();
  if (QFileInfo(QDir(cwd).filePath("config/fers/param_defs.txt")).exists()) {
    return QDir(cwd).absoluteFilePath("codaq_last.conf");
  }

  const QString app_dir = QCoreApplication::applicationDirPath();
  const QStringList candidates = {
      QDir(app_dir).absoluteFilePath("../../.."),
      QDir(app_dir).absoluteFilePath("../.."),
      QDir(app_dir).absoluteFilePath("..")
  };
  for (const QString &candidate : candidates) {
    if (QFileInfo(QDir(candidate).filePath("config/fers/param_defs.txt")).exists()) {
      return QDir(candidate).absoluteFilePath("codaq_last.conf");
    }
  }

  return QDir(cwd).absoluteFilePath("codaq_last.conf");
}

bool readTextFile(const QString &path, QString *contents, QString *error) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    if (error) {
      *error = file.errorString();
    }
    return false;
  }
  QTextStream in(&file);
  if (contents) {
    *contents = in.readAll();
  }
  return true;
}

QString legacyRuntimeConfiguration() {
  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2/conf");
  const QString contents = settings.value("runtimeConfig").toString();
  settings.endGroup();
  return contents;
}

void clearLegacyRuntimeConfiguration() {
  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2/conf");
  settings.remove("runtimeConfig");
  settings.remove("templateConfigFile");
  settings.endGroup();
}

QString defaultRuntimeConfiguration() {
  return QStringLiteral(R"CODAQ([RunControl]
config_log_path = "./"
EUDAQ_CTRL_PRODUCER_LAST_START = my_fers0,my_fers1
EUDAQ_CTRL_PRODUCER_FIRST_STOP = my_fers1,my_fers0
EUDAQ_CTRL_PRODUCER_STOP_DRAIN_MS = 3000
ADDITIONAL_DISPLAY_NUMBERS = "log,_SERVER,my_fers0,FERS_INFO,my_fers1,FERS_INFO"

[DataCollector.my_dc0]
EUDAQ_MN =
EUDAQ_FW = native
EUDAQ_FW_PATTERN = run$3R$X
EUDAQ_DATACOL_SEND_MONITOR_FRACTION = 10
FERS_PARALLEL_EVENT_BUILDER = 1
FERS_EVENT_BUILDER_THREADS = 4
FERS_EVENT_BUILDER_RING_SIZE = 65536
FERS_EVENT_BUILDER_QUEUE_SIZE = 65536
FERS_EVENT_WRITER_QUEUE_MB = 512
FERS_EVENT_BUILDER_DROP_ON_FULL = 0
FERS_EVENT_BUILDER_FULL_MASK = 31
FERS_ENABLE_EVENT_SYNC = 1
FERS_SYNC_EXPECTED_CONNECTIONS = 5
FERS_SYNC_DROP_WARN_EVERY = 1000
FERS_MONITOR_DRS_MAX_SAMPLES = 20
FERS_LATEST_EVENT_DUMP_ENABLE = 1
FERS_LATEST_EVENT_DUMP_HZ = 1
FERS_LATEST_EVENT_DUMP_FILE = latest_event.raw
FERS_HISTOGRAM_ENABLE = 1
FERS_HISTOGRAM_FILE = fers_histograms.bin
FERS_HISTOGRAM_PUBLISH_SECONDS = 2
FERS_HISTOGRAM_QUEUE_SIZE = 65536
FERS_DISABLE_PRINT = 1
PRIOR_TIMESTAMP = 0

[Producer.my_drs0]
EUDAQ_DC = my_dc0
DRS_PLANE_ID = 20
DRS_DURATION_BUSY_MS = 1
DRS_ENABLE_TIMESTAMP = 1
DRS_ENABLE_TRIGERNUMBER = 1
DRS_DEBUG_TRIGGER_PRINT = 0
DRS_PAYLOAD_MODE = decoded
DRS_CORRECTION_TABLE_DIR = drs_correction
DRS_DEV_LOCK_PATH = mydrs0
DRS_CONF_FILE = "config/drs/WaveDumpConfig_X742.txt"
DRS_BASELINE_CORR = 1

[Producer.my_drs1]
EUDAQ_DC = my_dc0
DRS_PLANE_ID = 21
DRS_DURATION_BUSY_MS = 1
DRS_ENABLE_TIMESTAMP = 1
DRS_ENABLE_TRIGERNUMBER = 1
DRS_DEBUG_TRIGGER_PRINT = 0
DRS_PAYLOAD_MODE = decoded
DRS_CORRECTION_TABLE_DIR = drs_correction
DRS_DEV_LOCK_PATH = mydrs1
DRS_CONF_FILE = "config/drs/WaveDumpConfig_X742.txt"
DRS_BASELINE_CORR = 1

[Producer.my_drs2]
EUDAQ_DC = my_dc0
DRS_PLANE_ID = 22
DRS_DURATION_BUSY_MS = 1
DRS_ENABLE_TIMESTAMP = 1
DRS_ENABLE_TRIGERNUMBER = 1
DRS_DEBUG_TRIGGER_PRINT = 0
DRS_PAYLOAD_MODE = decoded
DRS_CORRECTION_TABLE_DIR = drs_correction
DRS_DEV_LOCK_PATH = mydrs2
DRS_CONF_FILE = "config/drs/WaveDumpConfig_X742.txt"
DRS_BASELINE_CORR = 1

[Producer.my_fers0]
EUDAQ_DC = my_dc0
EX0_PLANE_ID = 0
EX0_DURATION_BUSY_MS = 1
EX0_ENABLE_TIMESTAMP = 1
EX0_ENABLE_TRIGERNUMBER = 1
FERS_DEV_LOCK_PATH = myfers0
FERS_CONF_FILE = "config/fers/config_last.txt"
FERS_DisablePedestalCalibration = 0
FERS_SPILL_DETECT = 0
FERS_SW_TRIGGER = 0
FERS_NO_TRIGG = -1
FERS_DEBUG_STARTUP = 0
FERS_DEBUG_TRIGGER_PRINT = 0
FERS_TRIGGER_ENABLED_AT_START = 1
FERS_DISABLE_T0_ON_STOP = 1
FERS_DISABLE_T1_ON_STOP = 1
FERS_DIRECT_READ = 1
FERS_RO_MODE = 0
FERS_ACQ_MODE = 1

[Producer.my_fers1]
EUDAQ_DC = my_dc0
EX0_PLANE_ID = 1
EX0_DURATION_BUSY_MS = 1
EX0_ENABLE_TIMESTAMP = 1
EX0_ENABLE_TRIGERNUMBER = 1
FERS_DEV_LOCK_PATH = myfers1
FERS_CONF_FILE = "config/fers/config_last.txt"
FERS_DisablePedestalCalibration = 0
FERS_SPILL_DETECT = 0
FERS_SW_TRIGGER = 0
FERS_NO_TRIGG = -1
FERS_DEBUG_STARTUP = 0
FERS_DEBUG_TRIGGER_PRINT = 0
FERS_TRIGGER_ENABLED_AT_START = 1
FERS_DISABLE_T0_ON_STOP = 1
FERS_DISABLE_T1_ON_STOP = 1
FERS_DIRECT_READ = 1
FERS_RO_MODE = 0
FERS_ACQ_MODE = 1
)CODAQ");
}

QString migrateRuntimeConfiguration(QString contents, bool *changed = nullptr) {
  const QString before = contents;
  contents.replace("FERS_CONF_FILE = \"config/fers/Janus_Config.txt\"",
                   "FERS_CONF_FILE = \"config/fers/config_last.txt\"");
  contents.replace("FERS_CONF_FILE = config/fers/Janus_Config.txt",
                   "FERS_CONF_FILE = config/fers/config_last.txt");
  if (changed) {
    *changed = (contents != before);
  }
  return contents;
}

bool parseSectionHeader(const QString &line, QString *section) {
  const QString trimmed = line.trimmed();
  if (!trimmed.startsWith("[") || !trimmed.endsWith("]")) {
    return false;
  }
  if (section) {
    *section = trimmed.mid(1, trimmed.size() - 2).trimmed();
  }
  return true;
}

bool splitConfigLine(const QString &line, QString *key, QString *value) {
  const QString trimmed = line.trimmed();
  if (trimmed.isEmpty() || trimmed.startsWith("#") || trimmed.startsWith(";") ||
      trimmed.startsWith("[")) {
    return false;
  }
  const int eq = trimmed.indexOf('=');
  if (eq < 0) {
    return false;
  }
  const QString parsed_key = trimmed.left(eq).trimmed();
  if (parsed_key.isEmpty()) {
    return false;
  }
  if (key) {
    *key = parsed_key;
  }
  if (value) {
    *value = trimmed.mid(eq + 1).trimmed();
  }
  return true;
}

QString cleanComment(QString line) {
  line = line.trimmed();
  while (line.startsWith("#") || line.startsWith(";")) {
    line = line.mid(1).trimmed();
  }
  return line;
}

bool looksLikeCommentedConfig(const QString &comment) {
  const int eq = comment.indexOf('=');
  if (eq < 0) {
    return false;
  }
  const QString maybe_key = comment.left(eq).trimmed();
  if (maybe_key.isEmpty()) {
    return false;
  }
  for (const QChar ch : maybe_key) {
    if (!ch.isLetterOrNumber() && ch != '_') {
      return false;
    }
  }
  return true;
}

bool allDigits(const QString &text) {
  if (text.isEmpty()) {
    return false;
  }
  for (const QChar ch : text) {
    if (!ch.isDigit()) {
      return false;
    }
  }
  return true;
}

QString deviceFamily(const QString &section) {
  const QString drs_prefix = "Producer.my_drs";
  const QString fers_prefix = "Producer.my_fers";
  if (section.startsWith(drs_prefix) &&
      allDigits(section.mid(drs_prefix.size()))) {
    return drs_prefix + "*";
  }
  if (section.startsWith(fers_prefix) &&
      allDigits(section.mid(fers_prefix.size()))) {
    return fers_prefix + "*";
  }
  return QString();
}

QString sharedKey(const QString &family, const QString &key) {
  return family + "\n" + key;
}

bool hideFromConfTab(const QString &section, const QString &key) {
  const QString family = deviceFamily(section);
  if (family == "Producer.my_drs*") {
    // These values are derived from the Devices/DRS tabs or from run output
    // selection.  The remaining DRS producer values are genuine shared
    // runtime controls and are shown once in the Conf tab.
    return key == "EUDAQ_DC" ||
           key == "DRS_PLANE_ID" ||
           key == "DRS_PAYLOAD_MODE" ||
           key == "DRS_CORRECTION_TABLE_DIR" ||
           key == "DRS_DEV_LOCK_PATH" ||
           key == "DRS_CONF_FILE" ||
           key == "DRS_BASELINE_CORR";
  }
  if (family == "Producer.my_fers*") {
    // Per-board routing, identity, mapped Janus file, readout mode, and stop
    // output gating are generated by the Devices/FERS/Run Control tabs.  Other
    // producer controls are shared by every FERS board and remain editable here.
    return key == "EUDAQ_DC" ||
           key == "EX0_PLANE_ID" ||
           key == "FERS_DEV_LOCK_PATH" ||
           key == "FERS_CONF_FILE" ||
           key == "FERS_RO_MODE" ||
           key == "FERS_TRIGGER_ENABLED_AT_START" ||
           key == "FERS_DISABLE_T0_ON_STOP" ||
           key == "FERS_DISABLE_T1_ON_STOP";
  }
  if (section == "RunControl") {
    return key == "config_log_path" ||
           key == "EUDAQ_CTRL_PRODUCER_LAST_START" ||
           key == "EUDAQ_CTRL_PRODUCER_FIRST_STOP" ||
           key == "EUDAQ_CTRL_PRODUCER_STOP_DRAIN_MS" ||
           key == "ADDITIONAL_DISPLAY_NUMBERS";
  }
  if (section == "DataCollector.my_dc0") {
    return key == "FERS_PARALLEL_EVENT_BUILDER" ||
           key == "FERS_EVENT_BUILDER_FULL_MASK" ||
           key == "FERS_ENABLE_EVENT_SYNC" ||
           key == "FERS_SYNC_EXPECTED_CONNECTIONS";
  }
  return false;
}

void appendUnique(QStringList *items, const QString &item) {
  const QString trimmed = item.trimmed();
  if (!trimmed.isEmpty() && !items->contains(trimmed)) {
    *items << trimmed;
  }
}

struct SharedCandidate {
  QString family;
  QString key;
  QString value;
  bool same_value = true;
  std::vector<int> records;
  QStringList tooltips;
  QStringList sections;
};
}

CalvisionConfTab::CalvisionConfTab(QWidget *parent)
    : QWidget(parent),
      m_scroll(nullptr),
      m_form_layout(nullptr),
      m_status(nullptr),
      m_loading(false),
      m_dirty(false) {
  setupUi();
  loadSettings();
}

void CalvisionConfTab::setupUi() {
  QVBoxLayout *layout = new QVBoxLayout(this);

  QLabel *intro = new QLabel(
      "Edit run-time settings here. The GUI owns and persists this "
      "configuration in ./codaq_last.conf; there is no external daq.conf. "
      "DRS producer settings are shared by all DRS boards, and FERS producer "
      "settings are shared by all FERS boards. Per-board identities, hardware "
      "configuration files, payload/event-building modes, output paths, and "
      "start/stop sequencing are controlled by their dedicated GUI fields and "
      "therefore remain hidden here. Init saves these settings and generates "
      "the temporary /tmp coDAQ configuration.",
      this);
  intro->setWordWrap(true);
  layout->addWidget(intro);

  QHBoxLayout *actions = new QHBoxLayout();
  actions->addStretch(1);
  QPushButton *reload = new QPushButton("Reload Saved", this);
  QPushButton *defaults = new QPushButton("Restore Defaults", this);
  QPushButton *save = new QPushButton("Save", this);
  actions->addWidget(reload);
  actions->addWidget(defaults);
  actions->addWidget(save);
  layout->addLayout(actions);

  m_scroll = new QScrollArea(this);
  m_scroll->setWidgetResizable(true);
  QWidget *form_widget = new QWidget(m_scroll);
  m_form_layout = new QVBoxLayout(form_widget);
  m_form_layout->setContentsMargins(4, 4, 4, 4);
  m_form_layout->setSpacing(8);
  m_scroll->setWidget(form_widget);
  layout->addWidget(m_scroll, 1);

  m_status = new QLabel(this);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);

  connect(reload, &QPushButton::clicked, this, [this]() {
    if (!m_dirty || QMessageBox::question(
            this, "Reload settings",
            "Discard unsaved changes and reload the saved GUI settings?",
            QMessageBox::Ok | QMessageBox::Cancel) == QMessageBox::Ok) {
      loadSettings();
    }
  });

  connect(defaults, &QPushButton::clicked, this, [this]() {
    if (QMessageBox::question(
            this, "Restore defaults",
            "Replace the current Conf-tab values with built-in defaults?",
            QMessageBox::Ok | QMessageBox::Cancel) != QMessageBox::Ok) {
      return;
    }
    if (!writeInternalTemplate(defaultRuntimeConfiguration()) ||
        !loadTemplate()) {
      return;
    }
    m_dirty = true;
    setStatus("Defaults loaded. Click Save, Init, or Configure to persist them.");
  });

  connect(save, &QPushButton::clicked, this, [this]() {
    saveTemplate();
  });

}

void CalvisionConfTab::loadSettings() {
  const QString last_path = lastRuntimeConfigurationPath();
  QString contents;
  QString source;
  if (QFile::exists(last_path)) {
    QString error;
    if (!readTextFile(last_path, &contents, &error)) {
      setStatus("Could not read saved Conf-tab settings from " + last_path +
                ": " + error);
      return;
    }
    source = last_path;
  }

  if (contents.trimmed().isEmpty()) {
    contents = legacyRuntimeConfiguration();
    if (!contents.trimmed().isEmpty()) {
      source = "legacy Qt settings";
    } else {
      contents = defaultRuntimeConfiguration();
      source = "built-in defaults";
    }
    if (!writeLastConfiguration(contents)) {
      return;
    }
  }

  bool migrated = false;
  contents = migrateRuntimeConfiguration(contents, &migrated);
  if (migrated && !writeLastConfiguration(contents)) {
    return;
  }

  clearLegacyRuntimeConfiguration();
  if (writeInternalTemplate(contents) && loadTemplate()) {
    setStatus("Loaded Conf-tab settings from " + source +
              "; persistent copy is " + last_path + ".");
  }
}

QString CalvisionConfTab::templatePath() const {
  return internalConfTemplatePath();
}

bool CalvisionConfTab::writeInternalTemplate(const QString &contents) {
  QSaveFile file(templatePath());
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    setStatus("Could not create internal runtime configuration: " +
              file.errorString());
    return false;
  }
  const QByteArray encoded = contents.toUtf8();
  if (file.write(encoded) != encoded.size() || !file.commit()) {
    setStatus("Could not save internal runtime configuration: " +
              file.errorString());
    return false;
  }
  return true;
}

bool CalvisionConfTab::writeLastConfiguration(const QString &contents) {
  const QString path = lastRuntimeConfigurationPath();
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    setStatus("Could not create saved Conf-tab settings file " + path +
              ": " + file.errorString());
    return false;
  }
  const QByteArray encoded = contents.toUtf8();
  if (file.write(encoded) != encoded.size() || !file.commit()) {
    setStatus("Could not save Conf-tab settings file " + path +
              ": " + file.errorString());
    return false;
  }
  return true;
}

bool CalvisionConfTab::loadTemplate() {
  const QString path = templatePath();
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    m_loading = true;
    clearForm();
    m_loading = false;
    m_dirty = false;
    setStatus("Could not read the GUI's internal runtime configuration.");
    return false;
  }

  m_loading = true;
  clearForm();
  m_records.clear();

  QTextStream in(&file);
  QString current_section;
  QStringList pending_comments;
  int entry_count = 0;
  int hidden_count = 0;
  while (!in.atEnd()) {
    const QString line = in.readLine();
    const QString trimmed = line.trimmed();
    QString section;
    if (parseSectionHeader(line, &section)) {
      current_section = section;
      pending_comments.clear();
      continue;
    }

    if (trimmed.isEmpty()) {
      pending_comments.clear();
      continue;
    }

    if (trimmed.startsWith("#") || trimmed.startsWith(";")) {
      const QString comment = cleanComment(trimmed);
      if (!comment.isEmpty() && !looksLikeCommentedConfig(comment)) {
        pending_comments << comment;
      }
      continue;
    }

    QString key;
    QString value;
    if (current_section.isEmpty() ||
        !splitConfigLine(line, &key, &value)) {
      pending_comments.clear();
      continue;
    }
    ConfigRecord record;
    record.section = current_section;
    record.key = key;
    record.value = value;
    record.tooltip = pending_comments.join("\n");
    record.hidden = hideFromConfTab(record.section, record.key);
    if (record.hidden) {
      ++hidden_count;
    }
    m_records.push_back(record);
    pending_comments.clear();
    ++entry_count;
  }

  buildForm();

  if (entry_count == 0) {
    auto label = new QLabel("No active KEY = VALUE entries found.", m_scroll);
    label->setWordWrap(true);
    m_form_layout->addWidget(label);
  }
  m_form_layout->addStretch(1);

  m_loading = false;
  m_dirty = false;
  setStatus("Loaded " + QString::number(entry_count) +
            " active config values as " + QString::number(m_entries.size()) +
            " editable GUI settings; " + QString::number(hidden_count) +
            " generated or dedicated-tab fields are preserved but hidden.");
  return true;
}

bool CalvisionConfTab::saveTemplate() {
  if (m_records.empty()) {
    QMessageBox::warning(this, "Conf",
                         "No active config values are loaded; refusing to "
                         "overwrite the template.");
    return false;
  }

  QString contents;
  QTextStream out(&contents, QIODevice::WriteOnly);
  QString last_section;
  bool wrote_any = false;
  for (const ConfigRecord &record : m_records) {
    if (record.hidden) {
      if (record.section != last_section) {
        if (wrote_any) {
          out << "\n";
        }
        out << "[" << record.section << "]\n";
        last_section = record.section;
      }
      out << record.key << " = " << record.value << "\n";
      wrote_any = true;
      continue;
    }
    if (record.entry_index < 0 ||
        record.entry_index >= static_cast<int>(m_entries.size())) {
      continue;
    }
    const ConfigEntry &entry = m_entries[record.entry_index];
    if (!entry.value) {
      continue;
    }
    if (record.section != last_section) {
      if (wrote_any) {
        out << "\n";
      }
      out << "[" << record.section << "]\n";
      last_section = record.section;
    }
    out << record.key << " = " << entry.value->text().trimmed() << "\n";
    wrote_any = true;
  }
  out.flush();
  if (!writeInternalTemplate(contents)) {
    QMessageBox::warning(this, "Conf",
                         "Could not save the internal runtime configuration.");
    return false;
  }
  if (!writeLastConfiguration(contents)) {
    QMessageBox::warning(this, "Conf",
                         "Could not save ./codaq_last.conf.");
    return false;
  }
  clearLegacyRuntimeConfiguration();
  m_dirty = false;
  setStatus("Saved Conf-tab settings to " + lastRuntimeConfigurationPath() +
            ".");
  return true;
}

void CalvisionConfTab::clearForm() {
  m_entries.clear();
  m_section_forms.clear();
  if (!m_form_layout) {
    return;
  }
  QLayoutItem *item = nullptr;
  while ((item = m_form_layout->takeAt(0)) != nullptr) {
    if (QWidget *widget = item->widget()) {
      delete widget;
    }
    delete item;
  }
}

void CalvisionConfTab::buildForm() {
  std::map<QString, SharedCandidate> candidates;
  for (int i = 0; i < static_cast<int>(m_records.size()); ++i) {
    const ConfigRecord &record = m_records[i];
    if (record.hidden) {
      continue;
    }
    const QString family = deviceFamily(record.section);
    if (family.isEmpty()) {
      continue;
    }
    const QString key = sharedKey(family, record.key);
    auto &candidate = candidates[key];
    if (candidate.records.empty()) {
      candidate.family = family;
      candidate.key = record.key;
      candidate.value = record.value;
    } else if (candidate.value != record.value) {
      candidate.same_value = false;
    }
    candidate.records.push_back(i);
    appendUnique(&candidate.tooltips, record.tooltip);
    appendUnique(&candidate.sections, record.section);
  }

  std::map<QString, int> shared_entries;
  for (int i = 0; i < static_cast<int>(m_records.size()); ++i) {
    ConfigRecord &record = m_records[i];
    if (record.hidden) {
      continue;
    }
    const QString family = deviceFamily(record.section);
    const QString key = sharedKey(family, record.key);
    auto candidate = candidates.find(key);
    // Every non-generated producer control is family-wide.  Show one field
    // even when the backing template currently contains only one board, and
    // normalize stale per-board differences on the next save.
    const bool use_shared = candidate != candidates.end() && !family.isEmpty();
    if (use_shared) {
      auto entry = shared_entries.find(key);
      if (entry == shared_entries.end()) {
        QString tooltip = candidate->second.tooltips.join("\n\n");
        const QString applies =
            "Applies to: " + candidate->second.sections.join(", ");
        tooltip = tooltip.isEmpty() ? applies : tooltip + "\n\n" + applies;
        if (!candidate->second.same_value) {
          tooltip += "\n\nExisting board values differ. Saving this field "
                     "will apply the displayed value to every board.";
        }
        const int entry_index = addConfigEntry(
            candidate->second.family == "Producer.my_drs*"
                ? "DRS producer settings (shared)"
                : "FERS producer settings (shared)",
            candidate->second.key,
            candidate->second.value,
            tooltip,
            candidate->second.records);
        for (const int record_index : candidate->second.records) {
          m_records[record_index].entry_index = entry_index;
        }
        shared_entries[key] = entry_index;
      }
      continue;
    }

    const int entry_index = addConfigEntry(record.section,
                                          record.key,
                                          record.value,
                                          record.tooltip,
                                          {i});
    record.entry_index = entry_index;
  }
}

QFormLayout *CalvisionConfTab::ensureSection(const QString &section) {
  auto existing = m_section_forms.find(section);
  if (existing != m_section_forms.end()) {
    return existing->second;
  }

  auto group = new QGroupBox(section, m_scroll);
  auto form = new QFormLayout(group);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  group->setLayout(form);
  m_form_layout->addWidget(group);
  m_section_forms[section] = form;
  return form;
}

int CalvisionConfTab::addConfigEntry(const QString &display_section,
                                     const QString &key,
                                     const QString &value,
                                     const QString &tooltip,
                                     const std::vector<int> &records) {
  QFormLayout *form = ensureSection(display_section);
  if (!form) {
    return -1;
  }
  QWidget *parent = form->parentWidget() ? form->parentWidget() : m_scroll;

  const bool is_stop_drain =
      display_section == "RunControl" &&
      key == "EUDAQ_CTRL_PRODUCER_STOP_DRAIN_MS";
  const bool is_drs_poll = key == "DRS_DURATION_BUSY_MS";
  const bool is_fers_poll = key == "EX0_DURATION_BUSY_MS";
  QString display_key = key;
  if (is_stop_drain) {
    display_key = "DRS stop drain delay (ms)";
  } else if (is_drs_poll) {
    display_key = "DRS readout polling interval (ms)";
  } else if (is_fers_poll) {
    display_key = "FERS readout polling interval (ms)";
  }
  auto label = new QLabel(display_key + " =", parent);
  auto edit = new QLineEdit(value, parent);
  edit->setMinimumWidth(360);
  if (is_stop_drain || is_drs_poll || is_fers_poll) {
    edit->setValidator(new QIntValidator(0, 600000, edit));
  }
  QString effective_tooltip = tooltip;
  if (is_drs_poll) {
    const QString explanation =
        "Minimum interval between DRS readout polls. This is software "
        "polling, not digitizer dead time. Use 1 ms for normal acquisition; "
        "large values can fill the digitizer buffer and lose triggers.";
    effective_tooltip = effective_tooltip.isEmpty()
        ? explanation : explanation + "\n\n" + effective_tooltip;
  } else if (is_fers_poll) {
    const QString explanation =
        "Minimum interval between FERS producer readout polls.";
    effective_tooltip = effective_tooltip.isEmpty()
        ? explanation : explanation + "\n\n" + effective_tooltip;
  }
  if (!effective_tooltip.trimmed().isEmpty()) {
    label->setToolTip(effective_tooltip);
    edit->setToolTip(effective_tooltip);
  }
  form->addRow(label, edit);
  m_entries.push_back({display_section, key, edit, records});
  const int entry_index = static_cast<int>(m_entries.size()) - 1;
  connect(edit, &QLineEdit::textChanged, this, [this]() {
    if (m_loading) {
      return;
    }
    m_dirty = true;
    setStatus("Modified. Save before Init or click Save.");
  });
  return entry_index;
}

void CalvisionConfTab::setStatus(const QString &text) {
  if (m_status) {
    m_status->setText(text);
  }
}
