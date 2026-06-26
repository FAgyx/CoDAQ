#include "CalvisionDrsTab.hh"

#include <QComboBox>
#include <QDir>
#include <QDoubleValidator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSaveFile>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {
constexpr const char *kDefaultDrsConfigPath =
    "config/drs/WaveDumpConfig_X742.txt";
constexpr const char *kLastDrsConfigPath =
    "config/drs/config_last.txt";

// DT5742B/TR0 voltage presentation (mezzanine PCB revision >= 1).
//
// The DC-offset DAC is specified by CAEN as a 16-bit setting spanning
// -1 V to +1 V.  The fast-trigger threshold calibration follows the values
// in CAEN UM5695, table 2.1: DAC 26214 is 0 mV at the TR0 connector and a
// -100 mV connector threshold is DAC 24894 (1320 counts per 100 mV).  The
// GUI presents threshold voltage after the PCB-revision >= 1 onboard x1/2
// attenuation, so its slope is 26.4 DAC counts per displayed mV.  Keep the
// two conversions independent: WaveDump and the hardware still receive the
// raw 16-bit values.
constexpr double kTr0DacMaximum = 65535.0;
constexpr double kTr0DcMinimumMv = -1000.0;
constexpr double kTr0DcSpanMv = 2000.0;
constexpr double kTr0ThresholdZeroDac = 26214.0;
constexpr double kTr0ThresholdDacPerMv = 26.4;

enum class Tr0VoltageKind {
  None,
  DcOffset,
  TriggerThreshold
};

Tr0VoltageKind tr0VoltageKind(const QString &section, const QString &key) {
  if (section != "TR0") {
    return Tr0VoltageKind::None;
  }
  if (key == "DC_OFFSET") {
    return Tr0VoltageKind::DcOffset;
  }
  if (key == "TRIGGER_THRESHOLD") {
    return Tr0VoltageKind::TriggerThreshold;
  }
  return Tr0VoltageKind::None;
}

double tr0DacToMv(Tr0VoltageKind kind, double dac) {
  if (kind == Tr0VoltageKind::DcOffset) {
    return kTr0DcMinimumMv + dac * kTr0DcSpanMv / kTr0DacMaximum;
  }
  return (dac - kTr0ThresholdZeroDac) / kTr0ThresholdDacPerMv;
}

double tr0MvToDac(Tr0VoltageKind kind, double mv) {
  if (kind == Tr0VoltageKind::DcOffset) {
    return (mv - kTr0DcMinimumMv) * kTr0DacMaximum / kTr0DcSpanMv;
  }
  return kTr0ThresholdZeroDac + mv * kTr0ThresholdDacPerMv;
}

bool parseTr0Dac(const QString &text, uint32_t *dac) {
  bool ok = false;
  const uint32_t parsed = text.trimmed().toUInt(&ok, 0);
  if (!ok || parsed > static_cast<uint32_t>(kTr0DacMaximum)) {
    return false;
  }
  if (dac) {
    *dac = parsed;
  }
  return true;
}

QString tr0VoltageDisplay(Tr0VoltageKind kind, const QString &raw_dac) {
  uint32_t dac = 0;
  if (!parseTr0Dac(raw_dac, &dac)) {
    return raw_dac.trimmed();
  }
  return QString::number(tr0DacToMv(kind, dac), 'f', 3);
}

bool tr0VoltageToRawDac(Tr0VoltageKind kind,
                        const QString &voltage_text,
                        QString *raw_dac) {
  bool ok = false;
  const double mv = QLocale::c().toDouble(voltage_text.trimmed(), &ok);
  if (!ok || !std::isfinite(mv)) {
    return false;
  }
  const double dac = tr0MvToDac(kind, mv);
  if (dac < 0.0 || dac > kTr0DacMaximum) {
    return false;
  }
  if (raw_dac) {
    *raw_dac = QString::number(static_cast<qulonglong>(std::llround(dac)));
  }
  return true;
}

QString tr0RawDacTooltip(const QString &base, const QString &raw_dac) {
  QString text = base;
  if (!text.isEmpty()) {
    text += "\n";
  }
  text += raw_dac.trimmed().isEmpty()
              ? "Raw WaveDump DAC: inherited"
              : "Raw WaveDump DAC: " + raw_dac.trimmed();
  return text;
}

QStringList kDefaultSections() {
  return {"COMMON", "0", "1", "TR0"};
}

QString sectionTitle(const QString &section) {
  if (section == "COMMON") {
    return "COMMON";
  }
  if (section.startsWith("TR")) {
    return section;
  }
  return "Group " + section;
}

QString makeStateKey(const QString &section, const QString &key) {
  return section + "\n" + key;
}

bool isRemovedGroupSection(const QString &section) {
  return section == "2" || section == "3" || section == "TR1";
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

QString commentBody(const QString &line) {
  const QString trimmed = line.trimmed();
  if (!trimmed.startsWith("#") && !trimmed.startsWith(";")) {
    return QString();
  }
  return trimmed.mid(1).trimmed();
}

QStringList splitTokens(const QString &line) {
  QStringList tokens;
  QString token;
  bool in_quote = false;
  for (int i = 0; i < line.size(); ++i) {
    const QChar ch = line.at(i);
    if (ch == '"') {
      in_quote = !in_quote;
      continue;
    }
    if (ch.isSpace() && !in_quote) {
      if (!token.isEmpty()) {
        tokens << token;
        token.clear();
      }
      continue;
    }
    token += ch;
  }
  if (!token.isEmpty()) {
    tokens << token;
  }
  return tokens;
}

bool parseParamLine(const QString &line,
                    QString *key,
                    QString *value) {
  const QString trimmed = line.trimmed();
  if (trimmed.isEmpty() || trimmed.startsWith("#") ||
      trimmed.startsWith(";") || trimmed.startsWith("[")) {
    return false;
  }

  QString body = trimmed;
  const int hash = body.indexOf('#');
  if (hash >= 0) {
    body = body.left(hash).trimmed();
  }

  int split = -1;
  for (int i = 0; i < body.size(); ++i) {
    if (body.at(i).isSpace()) {
      split = i;
      break;
    }
  }
  if (split <= 0) {
    return false;
  }
  const QString parsed_key = body.left(split).trimmed();
  const QString parsed_value = body.mid(split + 1).trimmed();
  if (parsed_key.isEmpty() || parsed_value.isEmpty()) {
    return false;
  }
  if (key) {
    *key = parsed_key;
  }
  if (value) {
    *value = parsed_value;
  }
  return true;
}

bool parseBoardOverrideComment(const QString &line,
                               int *board,
                               QString *section,
                               QString *key,
                               QString *value) {
  QString body = commentBody(line);
  if (!body.startsWith("EUDAQ_DRS_BOARD")) {
    return false;
  }
  const QStringList tokens = splitTokens(body);
  if (tokens.size() < 5 || tokens.at(0) != "EUDAQ_DRS_BOARD") {
    return false;
  }

  bool ok = false;
  const int parsed_board = tokens.at(1).toInt(&ok);
  if (!ok) {
    return false;
  }

  QString parsed_section = tokens.at(2).trimmed();
  if (parsed_section.startsWith("[") && parsed_section.endsWith("]")) {
    parsed_section = parsed_section.mid(1, parsed_section.size() - 2).trimmed();
  }

  const QString parsed_key = tokens.at(3).trimmed();
  const int value_start = body.indexOf(parsed_key) + parsed_key.size();
  const QString parsed_value = body.mid(value_start).trimmed();
  if (parsed_section.isEmpty() || parsed_key.isEmpty() ||
      parsed_value.isEmpty()) {
    return false;
  }

  if (board) {
    *board = parsed_board;
  }
  if (section) {
    *section = parsed_section;
  }
  if (key) {
    *key = parsed_key;
  }
  if (value) {
    *value = parsed_value;
  }
  return true;
}

QString builtInDefaultValue(const QString &section, const QString &key) {
  if (section == "COMMON" && key == "ACQUISITION_MODE") {
    return "SW_CONTROLLED";
  }
  if (section == "COMMON" && key == "GPI_START_MODE") {
    return "LEVEL";
  }
  return QString();
}

QString normalizeLoadedValue(const QString &section,
                             const QString &key,
                             const QString &value) {
  const QString trimmed = value.trimmed();
  if (section == "COMMON" && key == "ACQUISITION_MODE") {
    if (trimmed == "S_IN_CONTROLLED") {
      return "GPI_CONTROLLED";
    }
    if (trimmed == "FIRST_TRIGGER_CONTROLLED") {
      return "FIRST_TRG_CONTROLLED";
    }
    if (trimmed == "LVDS_CONTROLLED") {
      return "SW_CONTROLLED";
    }
  }
  if (section == "COMMON" && key == "GPI_START_MODE") {
    if (trimmed == "START_STOP_ON_LEVEL") {
      return "LEVEL";
    }
    if (trimmed == "START_ON_EDGE") {
      return "EDGE";
    }
  }
  return value;
}

void addParam(std::vector<CalvisionDrsTab::ParamDef> *params,
              const QString &section,
              const QString &key,
              const QString &display,
              const QString &tooltip,
              const QStringList &options,
              bool optional,
              int *order,
              bool hidden = false) {
  CalvisionDrsTab::ParamDef param;
  param.section = section;
  param.key = key;
  param.display = display.isEmpty() ? key : display;
  param.tooltip = tooltip;
  param.options = options;
  param.optional = optional;
  param.hidden = hidden;
  param.order = (*order)++;
  params->push_back(param);
}
}

CalvisionDrsTab::CalvisionDrsTab(QWidget *parent)
    : QWidget(parent),
      m_path(nullptr),
      m_board_count(nullptr),
      m_tabs(nullptr),
      m_status(nullptr),
      m_auto_save_timer(new QTimer(this)),
      m_loading(false),
      m_dirty(false) {
  m_auto_save_timer->setSingleShot(true);
  m_auto_save_timer->setInterval(400);
  connect(m_auto_save_timer, &QTimer::timeout, this, [this]() {
    if (m_dirty) {
      saveConfig();
    }
  });
  buildDefinitions();
  setupUi();
  loadSettings();
}

void CalvisionDrsTab::setupUi() {
  auto layout = new QVBoxLayout(this);
  auto intro = new QLabel(
      "Edit the WaveDumpConfig_X742.txt settings used by DRS producers. "
      "Default values are written as normal WaveDump commands; B0/B1/... "
      "values are board overrides that coDAQ expands into per-board runtime "
      "config files during Init.",
      this);
  intro->setWordWrap(true);
  layout->addWidget(intro);

  auto top = new QHBoxLayout();
  top->addWidget(new QLabel("WaveDump config:", this));
  m_path = new QLineEdit(this);
  top->addWidget(m_path, 1);
  auto browse = new QPushButton("Browse", this);
  auto reload = new QPushButton("Reload", this);
  top->addWidget(browse);
  top->addWidget(reload);
  top->addSpacing(12);
  top->addWidget(new QLabel("Boards:", this));
  m_board_count = new QSpinBox(this);
  m_board_count->setRange(1, kMaxBoards);
  m_board_count->setValue(3);
  m_board_count->setToolTip(
      "Number of board override columns. B0 maps to my_drs0, "
      "B1 maps to my_drs1, and so on.");
  top->addWidget(m_board_count);
  layout->addLayout(top);

  m_tabs = new QTabWidget(this);
  layout->addWidget(m_tabs, 1);

  m_status = new QLabel(this);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);

  connect(browse, &QPushButton::clicked, this, [this]() {
    const QString start_dir =
        QFileInfo(configPath()).exists()
            ? QFileInfo(configPath()).absolutePath()
            : QDir::currentPath();
    const QString file = QFileDialog::getOpenFileName(
        this, "Select WaveDump DRS config", start_dir,
        "WaveDump config (*.txt);;All files (*)");
    if (!file.isEmpty()) {
      if (m_dirty && !saveConfig()) {
        return;
      }
      setConfigPath(file);
    }
  });
  connect(reload, &QPushButton::clicked, this, [this]() {
    if (m_dirty && !saveConfig()) {
      return;
    }
    loadConfig();
    clearForm();
    buildForm();
  });
  connect(m_path, &QLineEdit::editingFinished, this, [this]() {
    setConfigPath(m_path->text());
  });
  connect(m_board_count,
          static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged),
          this, [this]() {
            if (m_loading) {
              return;
            }
            clearForm();
            buildForm();
            saveSettings();
          });
}

void CalvisionDrsTab::loadSettings() {
  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2/drs");
  const QString path =
      settings.value("waveDumpConfigFile", defaultConfigPath()).toString();
  const int boards = settings.value("boardColumns", 3).toInt();
  settings.endGroup();

  const QString last_path = lastConfigPath();
  const QString remembered_path = normalizedConfigPath(path);
  const QString load_path =
      QFileInfo(last_path).exists()
          ? last_path
          : (QFileInfo(remembered_path).exists() ? remembered_path
                                                 : defaultConfigPath());

  m_loading = true;
  if (m_path) {
    m_path->setText(normalizedConfigPath(load_path));
  }
  if (m_board_count) {
    m_board_count->setValue(std::max(1, std::min(kMaxBoards, boards)));
  }
  m_loading = false;

  const bool loaded = loadConfig();
  buildForm();
  if (loaded && normalizedConfigPath(load_path) != last_path) {
    m_path->setText(last_path);
    saveConfig();
  }
}

QString CalvisionDrsTab::defaultConfigPath() const {
  return kDefaultDrsConfigPath;
}

QString CalvisionDrsTab::lastConfigPath() const {
  return kLastDrsConfigPath;
}

QString CalvisionDrsTab::normalizedConfigPath(const QString &path) const {
  const QString trimmed = path.trimmed();
  return trimmed.isEmpty() ? defaultConfigPath() : trimmed;
}

QString CalvisionDrsTab::configPath() const {
  return normalizedConfigPath(m_path ? m_path->text() : QString());
}

void CalvisionDrsTab::setConfigPath(const QString &path) {
  const QString source_path = normalizedConfigPath(path);
  if (m_path) {
    m_path->setText(source_path);
  }
  const bool loaded = loadConfig();
  clearForm();
  buildForm();
  if (loaded) {
    m_path->setText(lastConfigPath());
    saveConfig();
  } else if (QFileInfo(lastConfigPath()).exists()) {
    m_path->setText(lastConfigPath());
    loadConfig();
    clearForm();
    buildForm();
  }
  saveSettings();
}

QString CalvisionDrsTab::stateKey(const QString &section,
                                  const QString &key) const {
  return makeStateKey(section, key);
}

void CalvisionDrsTab::buildDefinitions() {
  m_sections = kDefaultSections();
  m_params.clear();
  int order = 0;

  addParam(&m_params, "COMMON", "OPEN", "OPEN",
           "WaveDump physical connection line. coDAQ Devices tab normally "
           "overrides link type, link number/PID, and node for each producer.",
           {}, false, &order);
  addParam(&m_params, "COMMON", "RECORD_LENGTH", "Record Length",
           "Number of samples in the acquisition window. X742 accepts 1024, "
           "520, 256, or 136.", {"1024", "520", "256", "136"}, false, &order);
  addParam(&m_params, "COMMON", "POST_TRIGGER", "Post Trigger",
           "Post-trigger size in percent of the acquisition window.",
           {}, false, &order);
  addParam(&m_params, "COMMON", "PULSE_POLARITY", "Pulse Polarity",
           "Input signal polarity.", {"POSITIVE", "NEGATIVE"}, false, &order);
  addParam(&m_params, "COMMON", "ACQUISITION_MODE", "Acquisition Control",
           "Controls how the DRS acquisition/run state is enabled. "
           "Register 0x8100 bits[1:0]: 00=SW_CONTROLLED, "
           "01=S-IN/GPI_CONTROLLED (GPI for Desktop/NIM, S-IN for VME), "
           "10=FIRST_TRG_CONTROLLED. coDAQ arms/disarms with bit[2]. "
           "Manual option 11=LVDS_CONTROLLED is VME-only, so it is not "
           "offered for this DT5742 Desktop/NIM setup.",
           {"SW_CONTROLLED", "GPI_CONTROLLED", "FIRST_TRG_CONTROLLED"},
           false, &order);
  addParam(&m_params, "COMMON", "GPI_START_MODE", "GPI Start Mode",
           "Only used with Acquisition Control = GPI_CONTROLLED. LEVEL "
           "means bit[11]=0: acquisition runs while GPI is high and stops "
           "while GPI is low. EDGE means bit[11]=1: acquisition starts on "
           "the GPI rising edge and must be stopped by software; this "
           "requires ROC FPGA firmware revision 4.22 or newer. coDAQ writes "
           "bit[11]=0 when Acquisition Control is not GPI_CONTROLLED.",
           {"LEVEL", "EDGE"}, false, &order);
  addParam(&m_params, "COMMON", "EXTERNAL_TRIGGER", "External Trigger",
           "External trigger input mode.",
           {"DISABLED", "ACQUISITION_ONLY", "ACQUISITION_AND_TRGOUT"},
           false, &order);
  addParam(&m_params, "COMMON", "FAST_TRIGGER", "Fast Trigger",
           "Fast trigger input mode for X742.",
           {"DISABLED", "ACQUISITION_ONLY"}, false, &order);
  addParam(&m_params, "COMMON", "ENABLED_FAST_TRIGGER_DIGITIZING",
           "Fast Trigger Digitizing",
           "Digitize the fast trigger signal as channel 8 for each group.",
           {"YES", "NO"}, false, &order);
  addParam(&m_params, "COMMON", "CORRECTION_LEVEL",
           "WaveDump Correction Level",
           "WaveDump X742 manual-correction mask: value 1=capacitor-cell "
           "baseline, value 2=sample-position baseline, value 4=sampling time; "
           "7 enables all three. AUTO selects CAEN automatic tables. The "
           "coDAQ producer uses the separate Baseline correction checkbox as "
           "its master switch; leave this field AUTO unless using WaveDump "
           "manual correction tables.",
           {}, false, &order, true);
  addParam(&m_params, "COMMON", "DRS4_FREQUENCY", "DRS4 Frequency",
           "0=5 GHz, 1=2.5 GHz, 2=1 GHz, 3=750 MHz.",
           {"0", "1", "2", "3"}, false, &order);
  addParam(&m_params, "COMMON", "OUTPUT_FILE_FORMAT", "Output File Format",
           "WaveDump output file format.", {"BINARY", "ASCII"}, false, &order);
  addParam(&m_params, "COMMON", "OUTPUT_FILE_HEADER", "Output File Header",
           "Include WaveDump output headers.", {"YES", "NO"}, false, &order);
  addParam(&m_params, "COMMON", "TEST_PATTERN", "Test Pattern",
           "Replace ADC data with test pattern.", {"YES", "NO"}, false, &order);
  addParam(&m_params, "COMMON", "FPIO_LEVEL", "FPIO Level",
           "Front panel I/O LEMO level.", {"NIM", "TTL"}, false, &order);
  addParam(&m_params, "COMMON", "MAX_NUM_EVENTS_BLT", "Max Events BLT",
           "Maximum number of events per block transfer.", {}, true, &order);
  addParam(&m_params, "COMMON", "USE_INTERRUPT", "Use Interrupt",
           "Request interrupt when at least N events are ready; 0 disables.",
           {}, true, &order);
  addParam(&m_params, "COMMON", "GNUPLOT_PATH", "Gnuplot Path",
           "WaveDump plotting executable path.", {}, true, &order);
  addParam(&m_params, "COMMON", "DECIMATION_FACTOR", "Decimation Factor",
           "Digitizer decimation factor.", {}, true, &order);
  addParam(&m_params, "COMMON", "ENABLE_DES_MODE", "Enable DES Mode",
           "Double sampling mode for supported boards.", {"YES", "NO"},
           true, &order);
  addParam(&m_params, "COMMON", "SKIP_STARTUP_CALIBRATION",
           "Skip Startup Calibration",
           "YES skips the startup calibration.", {"YES", "NO"}, true, &order);
  addParam(&m_params, "COMMON", "WRITE_REGISTER", "Write Register",
           "Optional direct register write: ADDRESS DATA MASK.", {},
           true, &order);

  const QStringList groups = {"0", "1"};
  for (const QString &section : groups) {
    addParam(&m_params, section, "ENABLE_INPUT", "Enable Input",
             "Enable or disable this DRS group.", {"YES", "NO"}, true, &order);
    addParam(&m_params, section, "DC_OFFSET", "DC Offset",
             "Group DC offset percent of full scale.", {}, true, &order);
    addParam(&m_params, section, "GRP_CH_DC_OFFSET", "Group Channel DC Offset",
             "Eight comma-separated per-channel offsets for this group.",
             {}, true, &order);
    addParam(&m_params, section, "BASELINE_LEVEL", "Baseline Level",
             "Alternative baseline setting accepted by WaveDump.", {},
             true, &order);
    addParam(&m_params, section, "TRIGGER_THRESHOLD", "Trigger Threshold",
             "Group trigger threshold.", {}, true, &order);
    addParam(&m_params, section, "GROUP_TRG_ENABLE_MASK",
             "Group Trigger Enable Mask",
             "Hex 8-bit group trigger enable mask.", {}, true, &order);
    addParam(&m_params, section, "CHANNEL_TRIGGER", "Channel Trigger",
             "Channel/group trigger mode.",
             {"DISABLED", "ACQUISITION_ONLY", "ACQUISITION_AND_TRGOUT",
              "TRGOUT_ONLY"},
             true, &order);
  }

  for (const QString &section : QStringList{"TR0"}) {
    addParam(&m_params, section, "DC_OFFSET",
             "DC Offset, connector-equivalent (mV)",
             "Positions the TR0 acquisition window; it is not added to the "
             "displayed waveform. The GUI value is before the PCB-revision "
             ">= 1 onboard x1/2 attenuation, so the DRS4 window-center shift "
             "is half the entered value. For example, 0 mV selects the "
             "nominal -500 to +500 mV DRS4 window; +500 mV selects about "
             "-250 to +750 mV. The raw conversion is "
             "DAC = round((mV + 1000) * 65535 / 2000).",
             {}, false, &order);
    addParam(&m_params, section, "TRIGGER_THRESHOLD",
             "Trigger Threshold at DRS4 (mV)",
             "TR0 comparison level after the onboard x1/2 attenuation for "
             "DT5742B mezzanine PCB revision >= 1. This is converted "
             "independently of DC Offset: "
             "DAC = round(26214 + 26.4 * mV). Negative mV values are valid.",
             {}, false, &order);
  }
}

bool CalvisionDrsTab::loadConfig() {
  buildDefinitions();
  m_values.clear();
  for (const ParamDef &param : m_params) {
    ParamState state;
    state.default_value = builtInDefaultValue(param.section, param.key);
    state.board_values.assign(kMaxBoards, QString());
    m_values[stateKey(param.section, param.key)] = state;
  }

  QFile file(configPath());
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    setStatus("Could not read DRS config: " + configPath());
    m_dirty = false;
    return false;
  }

  QString current_section = "COMMON";
  QTextStream in(&file);
  while (!in.atEnd()) {
    const QString line = in.readLine();
    QString section;
    if (parseSectionHeader(line, &section)) {
      current_section = section;
      if (!isRemovedGroupSection(current_section) &&
          !m_sections.contains(current_section)) {
        m_sections << current_section;
      }
      continue;
    }
    if (isRemovedGroupSection(current_section)) {
      continue;
    }

    int board = -1;
    QString override_section;
    QString override_key;
    QString override_value;
    if (parseBoardOverrideComment(line, &board, &override_section,
                                  &override_key, &override_value)) {
      if (isRemovedGroupSection(override_section)) {
        continue;
      }
      const QString id = stateKey(override_section, override_key);
      if (board >= 0 && board < kMaxBoards &&
          m_values.find(id) != m_values.end()) {
        m_values[id].board_values[board] =
            normalizeLoadedValue(override_section, override_key,
                                 override_value);
      }
      continue;
    }

    QString key;
    QString value;
    if (!parseParamLine(line, &key, &value)) {
      continue;
    }

    const QString id = stateKey(current_section, key);
    auto state_it = m_values.find(id);
    if (state_it == m_values.end()) {
      ParamDef param;
      param.section = current_section;
      param.key = key;
      param.display = key;
      param.optional = true;
      param.order = static_cast<int>(m_params.size());
      m_params.push_back(param);
      ParamState state;
      state.board_values.assign(kMaxBoards, QString());
      state_it = m_values.emplace(id, state).first;
    }
    state_it->second.default_value =
        normalizeLoadedValue(current_section, key, value);
  }

  m_loading = true;
  m_dirty = false;
  m_loading = false;
  setStatus("Loaded DRS WaveDump config: " +
            QFileInfo(configPath()).absoluteFilePath());
  return true;
}

void CalvisionDrsTab::clearForm() {
  if (!m_tabs) {
    return;
  }
  while (m_tabs->count() > 0) {
    QWidget *widget = m_tabs->widget(0);
    m_tabs->removeTab(0);
    delete widget;
  }
}

void CalvisionDrsTab::buildForm() {
  if (!m_tabs) {
    return;
  }
  for (const QString &section : m_sections) {
    m_tabs->addTab(buildSectionTab(section), sectionTitle(section));
  }
}

QWidget *CalvisionDrsTab::buildSectionTab(const QString &section) {
  auto content = new QWidget(m_tabs);
  auto grid = new QGridLayout(content);
  grid->setHorizontalSpacing(10);
  grid->setVerticalSpacing(6);
  grid->addWidget(new QLabel("<b>Parameter</b>", content), 0, 0,
                  Qt::AlignRight | Qt::AlignVCenter);
  grid->addWidget(new QLabel("<b>Default</b>", content), 0, 1);
  grid->setColumnStretch(1, 1);
  for (int board = 0; board < boardCount(); ++board) {
    auto header = new QLabel(QString("<b>B%1</b>").arg(board), content);
    header->setToolTip(QString("Override for my_drs%1. Blank means inherit "
                               "Default.").arg(board));
    grid->addWidget(header, 0, board + 2);
    grid->setColumnStretch(board + 2, 1);
  }

  int row = 1;
  if (section == "TR0") {
    auto note = new QLabel(
        "<b>TR0 voltage convention (PCB revision &gt;= 1, onboard x1/2 "
        "attenuation)</b><br>"
        "Trigger Threshold is entered at the DRS4 input, after attenuation; "
        "250 mV means a 250 mV comparator threshold and corresponds to "
        "500 mV at the connector. Negative thresholds are valid; select "
        "NEGATIVE Pulse Polarity for negative-going pulses.<br>"
        "DC Offset is connector-equivalent (before attenuation) and positions "
        "the 1 V DRS4 acquisition window; it is not added to the monitored "
        "waveform. DC Offset 0 mV gives approximately -500 to +500 mV at "
        "the DRS4 input; +500 mV gives approximately -250 to +750 mV.",
        content);
    note->setWordWrap(true);
    note->setTextFormat(Qt::RichText);
    note->setStyleSheet(
        "QLabel { background: #eef5ff; border: 1px solid #aac4e8; "
        "padding: 7px; }");
    grid->addWidget(note, row, 0, 1, boardCount() + 2);
    ++row;
  }
  for (const ParamDef &param : m_params) {
    if (param.section != section || param.hidden) {
      continue;
    }
    const auto state_it = m_values.find(stateKey(param.section, param.key));
    const QString default_value =
        state_it == m_values.end() ? QString()
                                   : state_it->second.default_value;
    auto label = new QLabel(param.display, content);
    label->setToolTip(editorTooltip(param, false));
    grid->addWidget(label, row, 0, Qt::AlignRight | Qt::AlignVCenter);
    grid->addWidget(makeEditor(content, param, default_value, false, -1),
                    row, 1);

    for (int board = 0; board < boardCount(); ++board) {
      const QString board_value =
          state_it == m_values.end() ? QString()
                                     : state_it->second.board_values[board];
      grid->addWidget(makeEditor(content, param, board_value, true, board),
                      row, board + 2);
    }
    ++row;
  }

  if (row == 1) {
    grid->addWidget(new QLabel("No configurable parameters found.", content),
                    1, 0, 1, boardCount() + 2);
  }
  return makeScrollPage(content, m_tabs);
}

QWidget *CalvisionDrsTab::makeEditor(QWidget *parent,
                                     const ParamDef &param,
                                     const QString &value,
                                     bool board_override,
                                     int board) {
  const QString tooltip = editorTooltip(param, board_override);
  if (!param.options.isEmpty()) {
    auto combo = new QComboBox(parent);
    combo->setEditable(param.key != "ACQUISITION_MODE" &&
                       param.key != "GPI_START_MODE");
    if (board_override || param.optional) {
      combo->addItem("");
    }
    combo->addItems(param.options);
    if (!value.trimmed().isEmpty() && combo->findText(value.trimmed()) < 0) {
      combo->insertItem((board_override || param.optional) ? 1 : 0,
                        value.trimmed());
    }
    combo->setCurrentText(value.trimmed());
    combo->setToolTip(tooltip);
    connect(combo,
            static_cast<void (QComboBox::*)(const QString&)>(
                &QComboBox::currentTextChanged),
            this, [this, section = param.section, key = param.key,
                   board_override, board](const QString &text) {
              setParamValue(section, key, text.trimmed(),
                            board_override ? board : -1);
            });
    return combo;
  }

  const Tr0VoltageKind voltage_kind =
      tr0VoltageKind(param.section, param.key);
  if (voltage_kind != Tr0VoltageKind::None) {
    auto container = new QWidget(parent);
    auto row = new QHBoxLayout(container);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(6);

    auto edit = new QLineEdit(tr0VoltageDisplay(voltage_kind, value),
                              container);
    edit->setMinimumWidth(120);
    if (board_override) {
      edit->setPlaceholderText("inherit");
    }

    auto dac_label = new QLabel(container);
    dac_label->setMinimumWidth(78);
    dac_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    const auto set_dac_label =
        [dac_label, board_override](const QString &raw_dac) {
      dac_label->setText(raw_dac.trimmed().isEmpty()
                             ? (board_override ? "DAC: inherit" : "DAC: —")
                             : "DAC: " + raw_dac.trimmed());
    };
    set_dac_label(value);
    row->addWidget(edit, 1);
    row->addWidget(dac_label);

    const double minimum_mv = tr0DacToMv(voltage_kind, 0.0);
    const double maximum_mv =
        tr0DacToMv(voltage_kind, kTr0DacMaximum);
    auto validator = new QDoubleValidator(minimum_mv, maximum_mv, 3, edit);
    validator->setNotation(QDoubleValidator::StandardNotation);
    validator->setLocale(QLocale::c());
    edit->setValidator(validator);
    edit->setToolTip(tr0RawDacTooltip(tooltip, value));
    dac_label->setToolTip(tooltip);

    connect(edit, &QLineEdit::textChanged,
            this, [this, edit, set_dac_label, voltage_kind, tooltip,
                   section = param.section, key = param.key,
                   board_override, board](const QString &text) {
              if (text.trimmed().isEmpty()) {
                if (board_override) {
                  setParamValue(section, key, QString(), board);
                  edit->setToolTip(tr0RawDacTooltip(tooltip, QString()));
                  set_dac_label(QString());
                }
                return;
              }

              QString raw_dac;
              if (!tr0VoltageToRawDac(voltage_kind, text, &raw_dac)) {
                return;
              }
              setParamValue(section, key, raw_dac,
                            board_override ? board : -1);
              edit->setToolTip(tr0RawDacTooltip(tooltip, raw_dac));
              set_dac_label(raw_dac);
            });
    return container;
  }

  auto edit = new QLineEdit(value.trimmed(), parent);
  edit->setMinimumWidth(120);
  if (board_override || param.optional) {
    edit->setPlaceholderText(board_override ? "inherit" : "optional");
  }
  edit->setToolTip(tooltip);
  connect(edit, &QLineEdit::textChanged,
          this, [this, section = param.section, key = param.key,
                 board_override, board](const QString &text) {
            setParamValue(section, key, text.trimmed(),
                          board_override ? board : -1);
          });
  return edit;
}

QWidget *CalvisionDrsTab::makeScrollPage(QWidget *content,
                                         QWidget *parent) const {
  auto scroll = new QScrollArea(parent);
  scroll->setWidgetResizable(true);
  scroll->setWidget(content);
  return scroll;
}

QString CalvisionDrsTab::editorTooltip(const ParamDef &param,
                                       bool board_override) const {
  QString text = param.tooltip.trimmed();
  if (!param.options.isEmpty()) {
    if (!text.isEmpty()) {
      text += "\n";
    }
    text += "Options: " + param.options.join(", ");
  }
  if (param.optional) {
    if (!text.isEmpty()) {
      text += "\n";
    }
    text += "Blank default means this command is not written.";
  }
  if (board_override) {
    if (!text.isEmpty()) {
      text += "\n\n";
    }
    text += "Blank board value means inherit Default.";
  }
  return text;
}

QString CalvisionDrsTab::formatConfigLine(const QString &key,
                                          const QString &value) const {
  const QString trimmed_value = value.trimmed();
  if (key.size() >= 24) {
    return key + " " + trimmed_value;
  }
  return key.leftJustified(24, ' ') + trimmed_value;
}

bool CalvisionDrsTab::saveConfig() {
  if (m_auto_save_timer) {
    m_auto_save_timer->stop();
  }
  if (m_values.empty()) {
    QMessageBox::warning(this, "DRS",
                         "No DRS parameters are loaded; refusing to save.");
    return false;
  }

  QStringList lines;
  lines << "# ****************************************************************";
  lines << "# WaveDump Configuration File";
  lines << "# Generated by coDAQ DRS tab";
  lines << "# ****************************************************************";
  lines << "";
  lines << "# NOTE:";
  lines << "# The lines between the commands @OFF and @ON will be skipped.";
  lines << "# EUDAQ_DRS_BOARD comments are ignored by WaveDump and used by euRun";
  lines << "# to generate per-board runtime configs.";
  lines << "";

  for (const QString &section : m_sections) {
    lines << "# ----------------------------------------------------------------";
    lines << "# " + sectionTitle(section);
    lines << "# ----------------------------------------------------------------";
    lines << "[" + section + "]";
    for (const ParamDef &param : m_params) {
      if (param.section != section) {
        continue;
      }
      const auto state_it = m_values.find(stateKey(param.section, param.key));
      if (state_it == m_values.end()) {
        continue;
      }
      const QString value = state_it->second.default_value.trimmed();
      if (!value.isEmpty()) {
        lines << formatConfigLine(param.key, value);
      }
    }
    lines << "";
  }

  QStringList override_lines;
  for (int board = 0; board < kMaxBoards; ++board) {
    for (const ParamDef &param : m_params) {
      const auto state_it = m_values.find(stateKey(param.section, param.key));
      if (state_it == m_values.end()) {
        continue;
      }
      const QString value = state_it->second.board_values[board].trimmed();
      if (!value.isEmpty()) {
        override_lines
            << QString("# EUDAQ_DRS_BOARD %1 [%2] %3 %4")
                   .arg(board)
                   .arg(param.section)
                   .arg(param.key)
                   .arg(value);
      }
    }
  }

  if (!override_lines.isEmpty()) {
    lines << "# ****************************************************************";
    lines << "# coDAQ board overrides, ignored by WaveDump";
    lines << "# Syntax: # EUDAQ_DRS_BOARD <board> [SECTION] KEY VALUE";
    lines << "# ****************************************************************";
    lines << override_lines;
    lines << "";
  }

  QSaveFile file(configPath());
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
    QMessageBox::warning(this, "DRS",
                         "Could not write DRS config: " + configPath());
    return false;
  }
  QTextStream out(&file);
  for (const QString &line : lines) {
    out << line << "\n";
  }
  out.flush();
  if (!file.commit()) {
    QMessageBox::warning(this, "DRS",
                         "Could not publish DRS config: " + configPath());
    return false;
  }

  m_dirty = false;
  saveSettings();
  setStatus("Saved DRS WaveDump config: " +
            QFileInfo(configPath()).absoluteFilePath());
  return true;
}

void CalvisionDrsTab::saveSettings() const {
  QSettings settings("Calvision", "coDAQ");
  settings.beginGroup("euRun2/drs");
  settings.setValue("waveDumpConfigFile", configPath());
  if (m_board_count) {
    settings.setValue("boardColumns", m_board_count->value());
  }
  settings.endGroup();
}

void CalvisionDrsTab::setBoardCount(int count) {
  if (m_board_count) {
    m_board_count->setValue(std::max(1, std::min(kMaxBoards, count)));
  }
}

void CalvisionDrsTab::setParamValue(const QString &section,
                                    const QString &key,
                                    const QString &value,
                                    int board) {
  if (m_loading) {
    return;
  }
  const QString id = stateKey(section, key);
  auto state_it = m_values.find(id);
  if (state_it == m_values.end()) {
    return;
  }
  if (board < 0) {
    state_it->second.default_value = value;
  } else if (board >= 0 && board < kMaxBoards) {
    state_it->second.board_values[board] = value;
  }
  markDirty();
}

void CalvisionDrsTab::markDirty() {
  if (m_loading) {
    return;
  }
  m_dirty = true;
  setStatus("Modified. Auto-saving current DRS config...");
  if (m_auto_save_timer) {
    m_auto_save_timer->start();
  }
}

void CalvisionDrsTab::setStatus(const QString &text) {
  if (m_status) {
    m_status->setText(text);
  }
}

int CalvisionDrsTab::boardCount() const {
  return m_board_count ? m_board_count->value() : 3;
}
