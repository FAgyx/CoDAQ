#include "CalvisionMonitorTab.hh"

#include "eudaq/BufferSerializer.hh"
#include "eudaq/Event.hh"
#include "eudaq/Factory.hh"
#include "eudaq/RawEvent.hh"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStringList>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {

constexpr const char *kDefaultDumpPath =
  "/tmp/codaq_latest_event.raw";
constexpr const char *kDefaultFersHistogramPath =
  "/tmp/codaq_fers_histograms.bin";
constexpr uint32_t kDrsCompactPayloadMagic = 0x44525343;
constexpr uint32_t kDrsCorrectionTableMagic = 0x43534452;
constexpr uint32_t kDrsCorrectionTableVersion = 1;
constexpr uint32_t kFersHistogramMagic = 0x48534643;
constexpr uint32_t kFersHistogramVersion = 1;
constexpr int kDrsDecodedMaxGroups = 4;
constexpr int kDrsCompactGroups = 2;
constexpr int kDrsChannels = 8;
constexpr int kDrsPayloadChannels = 9;
constexpr int kDrsCorrectionChannels = 9;
constexpr int kDrsCorrectionGroups = 4;
constexpr int kDrsSamples = 1024;
constexpr int kDrsTriggerChunks = 128;
constexpr int kMaxLegendRows = 18;
constexpr float kDrsAdcMaximum = 4095.0f;
constexpr float kDrsChannelFullScaleMv = 1000.0f;
// Display TR0 after its PCB-revision >= 1 onboard x1/2 attenuation, i.e. at
// the DRS4 input.  Its displayed full scale is therefore 1 V, not the 2 V
// connector range.
constexpr float kDrsTr0FullScaleMv = 1000.0f;
constexpr float kDrsTr0ConnectorAttenuation = 2.0f;
constexpr float kDrsDacMaximum = 65535.0f;
constexpr float kDrsTr0ThresholdZeroDac = 26214.0f;
constexpr float kDrsTr0ThresholdDacPerMv = 13.2f;
constexpr int kFersChannels = 64;
constexpr int kFersHistKinds = 4;
constexpr int kFersHistBins = 4096;
constexpr int kFersTotHistBins = 1024;
constexpr size_t kFersSpectPayloadBytes = 696;
constexpr size_t kFersLegacySpectPayloadBytes = 680;

struct DrsCorrectionGroup {
  std::array<std::array<int16_t, kDrsSamples>, kDrsCorrectionChannels> cell{};
  std::array<std::array<int8_t, kDrsSamples>, kDrsCorrectionChannels> nsample{};
  std::array<float, kDrsSamples> time{};
};

struct DrsCorrectionTables {
  uint32_t serial = 0;
  uint32_t frequency = 0;
  std::array<DrsCorrectionGroup, kDrsCorrectionGroups> groups{};
};

enum FersHistKind {
  kFersHistHg = 0,
  kFersHistLg = 1,
  kFersHistToa = 2,
  kFersHistTot = 3
};

QMap<QString, QVector<uint32_t> > g_fers_histograms[kFersHistKinds];

uint32_t readLe32(const uint8_t *data){
  return static_cast<uint32_t>(data[0]) |
    (static_cast<uint32_t>(data[1]) << 8) |
    (static_cast<uint32_t>(data[2]) << 16) |
    (static_cast<uint32_t>(data[3]) << 24);
}

uint16_t readLe16(const uint8_t *data){
  return static_cast<uint16_t>(data[0]) |
    (static_cast<uint16_t>(data[1]) << 8);
}

uint64_t readLe64(const uint8_t *data){
  return static_cast<uint64_t>(data[0]) |
    (static_cast<uint64_t>(data[1]) << 8) |
    (static_cast<uint64_t>(data[2]) << 16) |
    (static_cast<uint64_t>(data[3]) << 24) |
    (static_cast<uint64_t>(data[4]) << 32) |
    (static_cast<uint64_t>(data[5]) << 40) |
    (static_cast<uint64_t>(data[6]) << 48) |
    (static_cast<uint64_t>(data[7]) << 56);
}

float readFloatLE(const uint8_t *data){
  const uint32_t bits = readLe32(data);
  float value = 0.0f;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

float readFloatBE(const uint8_t *data){
  const uint32_t bits =
    (static_cast<uint32_t>(data[0]) << 24) |
    (static_cast<uint32_t>(data[1]) << 16) |
    (static_cast<uint32_t>(data[2]) << 8) |
    static_cast<uint32_t>(data[3]);
  float value = 0.0f;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

double readDoubleLE(const uint8_t *data){
  const uint64_t bits = readLe64(data);
  double value = 0.0;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

bool readLe32(const std::vector<uint8_t> &data, size_t offset,
	      uint32_t *value){
  if(offset + sizeof(uint32_t) > data.size())
    return false;
  *value = readLe32(data.data() + offset);
  return true;
}

bool readLe64(const std::vector<uint8_t> &data, size_t offset,
	      uint64_t *value){
  if(offset + sizeof(uint64_t) > data.size())
    return false;
  *value = readLe64(data.data() + offset);
  return true;
}

uint32_t readMsbField(uint32_t value, unsigned offset, unsigned size){
  if(size == 32)
    return value;
  return (value << offset) >> (32 - size);
}

void appendTrace(QVector<CalvisionMonitorTrace> *traces,
		 const QString &label,
		 QVector<float> &&samples){
  if(!traces || samples.isEmpty())
    return;
  CalvisionMonitorTrace trace;
  trace.label = label;
  trace.samples = std::move(samples);
  traces->push_back(std::move(trace));
}

int traceBoard(const QString &label){
  if(!label.startsWith("DRS"))
    return -1;
  int pos = 3;
  int value = 0;
  bool have_digit = false;
  while(pos < label.size() && label[pos].isDigit()){
    have_digit = true;
    value = value * 10 + label[pos].digitValue();
    ++pos;
  }
  return have_digit ? value : -1;
}

int traceGroup(const QString &label){
  const int pos = label.indexOf(" G");
  if(pos < 0 || pos + 2 >= label.size())
    return -1;
  int cursor = pos + 2;
  int value = 0;
  bool have_digit = false;
  while(cursor < label.size() && label[cursor].isDigit()){
    have_digit = true;
    value = value * 10 + label[cursor].digitValue();
    ++cursor;
  }
  return have_digit ? value : -1;
}

int traceChannel(const QString &label){
  const int group = traceGroup(label);
  if(group < 0)
    return -1;
  const int pos = label.indexOf(" C");
  if(pos < 0 || pos + 2 >= label.size())
    return -1;
  int cursor = pos + 2;
  int value = 0;
  bool have_digit = false;
  while(cursor < label.size() && label[cursor].isDigit()){
    have_digit = true;
    value = value * 10 + label[cursor].digitValue();
    ++cursor;
  }
  if(!have_digit || value < 0 || value >= kDrsChannels)
    return -1;
  return group * kDrsChannels + value;
}

bool traceIsTr0(const QString &label){
  return label.contains("TR0");
}

int drsChannelMapKey(int board, int channel){
  return (board << 8) | (channel & 0xFF);
}

QString drsTraceDisplayLabel(const QString &label){
  if(traceIsTr0(label))
    return label;
  const int board = traceBoard(label);
  const int channel = traceChannel(label);
  if(board < 0 || channel < 0)
    return label;

  QString suffix;
  const int channel_pos = label.indexOf(" C");
  if(channel_pos >= 0){
    int cursor = channel_pos + 2;
    while(cursor < label.size() && label[cursor].isDigit())
      ++cursor;
    suffix = label.mid(cursor);
  }
  return QString("DRS%1 CH%2%3").arg(board).arg(channel).arg(suffix);
}

QString fersHistKey(int board, int channel){
  return QString("B%1 C%2").arg(board).arg(channel);
}

int fersHistBin(FersHistKind kind, uint32_t value){
  const int bins = kind == kFersHistTot ? kFersTotHistBins : kFersHistBins;
  if(kind == kFersHistHg || kind == kFersHistLg)
    return std::min<int>(bins - 1, static_cast<int>(value >> 2));
  return std::min<int>(bins - 1, static_cast<int>(value));
}

int fersHistBins(FersHistKind kind){
  return kind == kFersHistTot ? kFersTotHistBins : kFersHistBins;
}

QVector<uint32_t> &fersHistogram(FersHistKind kind,
				 int board,
				 int channel){
  QVector<uint32_t> &hist = g_fers_histograms[kind][fersHistKey(board, channel)];
  const int bins = fersHistBins(kind);
  if(hist.size() != bins)
    hist = QVector<uint32_t>(bins, 0);
  return hist;
}

QHash<QString, DrsCorrectionTables> &correctionCache(){
  static QHash<QString, DrsCorrectionTables> cache;
  return cache;
}

void clearLayoutWidgets(QGridLayout *layout, QWidget *parent_widget){
  if(!layout)
    return;

  QWidget *focus = QApplication::focusWidget();
  if(focus && parent_widget &&
     (focus == parent_widget || parent_widget->isAncestorOf(focus)))
    focus->clearFocus();

  while(auto item = layout->takeAt(0)){
    if(auto widget = item->widget()){
      widget->hide();
      widget->setEnabled(false);
      widget->disconnect();
      widget->setParent(nullptr);
      delete widget;
    }
    delete item;
  }
}

void makeSelectionControl(QAbstractButton *button){
  if(!button)
    return;
  button->setFocusPolicy(Qt::NoFocus);
}

bool loadCorrectionTables(const QString &path,
			  DrsCorrectionTables *tables,
			  QStringList *notes){
  if(path.trimmed().isEmpty())
    return false;

  QFileInfo info(path);
  if(!info.exists() || info.size() <= 0){
    if(notes)
      notes->append("compact correction missing: " + path);
    return false;
  }

  const QString cache_key = path + "|" +
    QString::number(info.lastModified().toMSecsSinceEpoch()) + "|" +
    QString::number(info.size());
  auto &cache = correctionCache();
  const auto cached = cache.find(cache_key);
  if(cached != cache.end()){
    if(tables)
      *tables = cached.value();
    return true;
  }

  QFile file(path);
  if(!file.open(QIODevice::ReadOnly)){
    if(notes)
      notes->append("compact correction unreadable: " + path);
    return false;
  }
  const QByteArray bytes = file.readAll();
  const uint8_t *data =
    reinterpret_cast<const uint8_t *>(bytes.constData());
  size_t offset = 0;
  auto need = [&](size_t count) {
    return offset + count <= static_cast<size_t>(bytes.size());
  };
  auto read_header_u32 = [&]() {
    const uint32_t value = readLe32(data + offset);
    offset += sizeof(uint32_t);
    return value;
  };

  if(!need(7 * sizeof(uint32_t)))
    return false;
  const uint32_t magic = read_header_u32();
  const uint32_t version = read_header_u32();
  DrsCorrectionTables parsed;
  parsed.serial = read_header_u32();
  parsed.frequency = read_header_u32();
  const uint32_t groups = read_header_u32();
  const uint32_t channels = read_header_u32();
  const uint32_t samples = read_header_u32();
  if(magic != kDrsCorrectionTableMagic ||
     version != kDrsCorrectionTableVersion ||
     groups != kDrsCorrectionGroups ||
     channels != kDrsCorrectionChannels ||
     samples != kDrsSamples){
    if(notes)
      notes->append("compact correction format mismatch: " + path);
    return false;
  }

  for(int group = 0; group < kDrsCorrectionGroups; ++group){
    auto &table = parsed.groups[group];
    for(int ch = 0; ch < kDrsCorrectionChannels; ++ch){
      for(int sample = 0; sample < kDrsSamples; ++sample){
	if(!need(sizeof(uint16_t)))
	  return false;
	table.cell[ch][sample] =
	  static_cast<int16_t>(readLe16(data + offset));
	offset += sizeof(uint16_t);
      }
    }
    for(int ch = 0; ch < kDrsCorrectionChannels; ++ch){
      for(int sample = 0; sample < kDrsSamples; ++sample){
	if(!need(sizeof(int8_t)))
	  return false;
	table.nsample[ch][sample] =
	  static_cast<int8_t>(data[offset++]);
      }
    }
    for(int sample = 0; sample < kDrsSamples; ++sample){
      if(!need(sizeof(float)))
	return false;
      table.time[sample] = readFloatLE(data + offset);
      offset += sizeof(float);
    }
  }

  cache.insert(cache_key, parsed);
  if(tables)
    *tables = parsed;
  return true;
}

float drsSamplePeriodNs(uint32_t frequency){
  switch(frequency){
  case 1:
    return static_cast<float>((1.0 / 2500.0) * 1000.0);
  case 2:
    return static_cast<float>((1.0 / 1000.0) * 1000.0);
  case 3:
    return static_cast<float>((1.0 / 750.0) * 1000.0);
  case 0:
  default:
    return static_cast<float>((1.0 / 5000.0) * 1000.0);
  }
}

void applyPeakCorrection(std::array<QVector<float>, kDrsChannels> *channels){
  if(!channels)
    return;
  for(auto &channel: *channels){
    if(channel.size() != kDrsSamples)
      return;
  }

  for(int ch = 0; ch < kDrsChannels; ++ch)
    (*channels)[ch][0] = (*channels)[ch][1];

  for(int sample = 1; sample < kDrsSamples; ++sample){
    int offset_count = 0;
    for(int ch = 0; ch < kDrsChannels; ++ch){
      const auto &channel = (*channels)[ch];
      if(sample == 1){
	if((channel[2] - channel[1]) > 30.0f){
	  offset_count++;
	}else if(((channel[3] - channel[1]) > 30.0f) &&
		 ((channel[3] - channel[2]) > 30.0f)){
	  offset_count++;
	}
      }else if(sample == kDrsSamples - 1){
	if((channel[kDrsSamples - 2] - channel[kDrsSamples - 1]) > 30.0f)
	  offset_count++;
      }else if((channel[sample - 1] - channel[sample]) > 30.0f){
	if((channel[sample + 1] - channel[sample]) > 30.0f){
	  offset_count++;
	}else if(sample == kDrsSamples - 2 ||
		 ((channel[sample + 2] - channel[sample]) > 30.0f)){
	  offset_count++;
	}
      }
    }

    if(offset_count != kDrsChannels)
      continue;

    for(int ch = 0; ch < kDrsChannels; ++ch){
      auto &channel = (*channels)[ch];
      if(sample == 1){
	if((channel[2] - channel[1]) > 30.0f){
	  channel[0] = channel[2];
	  channel[1] = channel[2];
	}else{
	  channel[0] = channel[3];
	  channel[1] = channel[3];
	  channel[2] = channel[3];
	}
      }else if(sample == kDrsSamples - 1){
	channel[kDrsSamples - 1] = channel[kDrsSamples - 2];
      }else if((channel[sample + 1] - channel[sample]) > 30.0f){
	channel[sample] = (channel[sample + 1] + channel[sample - 1]) / 2.0f;
      }else if(sample == kDrsSamples - 2){
	channel[kDrsSamples - 2] = channel[kDrsSamples - 3];
	channel[kDrsSamples - 1] = channel[kDrsSamples - 3];
      }else{
	const float value = (channel[sample + 2] + channel[sample - 1]) / 2.0f;
	channel[sample] = value;
	channel[sample + 1] = value;
      }
    }
  }
}

void applyDrsCorrection(std::array<QVector<float>, kDrsChannels> *channels,
			const DrsCorrectionTables &tables,
			int group,
			uint32_t frequency,
			uint32_t start_cell){
  if(!channels || group < 0 || group >= kDrsCorrectionGroups)
    return;
  const auto &table = tables.groups[group];
  const int start = static_cast<int>(start_cell % kDrsSamples);

  for(int ch = 0; ch < kDrsChannels; ++ch){
    auto &channel = (*channels)[ch];
    if(channel.size() != kDrsSamples)
      continue;
    for(int sample = 0; sample < kDrsSamples; ++sample){
      channel[sample] -=
	static_cast<float>(table.cell[ch][(start + sample) % kDrsSamples]);
      channel[sample] -= static_cast<float>(table.nsample[ch][sample]);
    }
  }

  applyPeakCorrection(channels);

  const float sample_period = drsSamplePeriodNs(frequency);
  std::array<float, kDrsSamples> time{};
  float t0 = table.time[start];
  time[0] = 0.0f;
  for(int sample = 1; sample < kDrsSamples; ++sample){
    float delta = table.time[(start + sample) % kDrsSamples] - t0;
    if(delta <= 0.0f)
      delta += sample_period * kDrsSamples;
    time[sample] = time[sample - 1] + delta;
    t0 = table.time[(start + sample) % kDrsSamples];
  }

  for(int ch = 0; ch < kDrsChannels; ++ch){
    auto &channel = (*channels)[ch];
    if(channel.size() != kDrsSamples)
      continue;
    QVector<float> corrected(kDrsSamples);
    corrected[0] = channel[1];
    int k = 0;
    for(int sample = 1; sample < kDrsSamples; ++sample){
      const float target_time = sample * sample_period;
      while(k < kDrsSamples - 1 && time[k] < target_time)
	k++;
      const int prev = std::max(0, k - 1);
      const float denom = time[k] - time[prev];
      const float vcorr =
	denom != 0.0f
	? ((channel[k] - channel[prev]) / denom) * (target_time - time[prev])
	: 0.0f;
      corrected[sample] = channel[prev] + vcorr;
      if(k > 0)
	k--;
    }
    channel = std::move(corrected);
  }
}

void applyDrsTriggerCorrection(QVector<float> *trigger,
			       const DrsCorrectionTables &tables,
			       int group,
			       uint32_t frequency,
			       uint32_t start_cell){
  if(!trigger || trigger->size() != kDrsSamples ||
     group < 0 || group >= kDrsCorrectionGroups)
    return;

  const auto &table = tables.groups[group];
  const int start = static_cast<int>(start_cell % kDrsSamples);
  constexpr int trigger_channel = kDrsChannels;

  for(int sample = 0; sample < kDrsSamples; ++sample){
    (*trigger)[sample] -=
      static_cast<float>(table.cell[trigger_channel][(start + sample) % kDrsSamples]);
    (*trigger)[sample] -=
      static_cast<float>(table.nsample[trigger_channel][sample]);
  }

  const float sample_period = drsSamplePeriodNs(frequency);
  std::array<float, kDrsSamples> time{};
  float t0 = table.time[start];
  time[0] = 0.0f;
  for(int sample = 1; sample < kDrsSamples; ++sample){
    float delta = table.time[(start + sample) % kDrsSamples] - t0;
    if(delta <= 0.0f)
      delta += sample_period * kDrsSamples;
    time[sample] = time[sample - 1] + delta;
    t0 = table.time[(start + sample) % kDrsSamples];
  }

  QVector<float> corrected(kDrsSamples);
  corrected[0] = (*trigger)[1];
  int k = 0;
  for(int sample = 1; sample < kDrsSamples; ++sample){
    const float target_time = sample * sample_period;
    while(k < kDrsSamples - 1 && time[k] < target_time)
      k++;
    const int prev = std::max(0, k - 1);
    const float denom = time[k] - time[prev];
    const float vcorr =
      denom != 0.0f
      ? (((*trigger)[k] - (*trigger)[prev]) / denom) * (target_time - time[prev])
      : 0.0f;
    corrected[sample] = (*trigger)[prev] + vcorr;
    if(k > 0)
      k--;
  }
  *trigger = std::move(corrected);
}

bool parseDecodedDrsPayload(const std::vector<uint8_t> &payload,
			    int board,
			    QVector<CalvisionMonitorTrace> *traces,
			    QStringList *notes){
  if(payload.size() < kDrsDecodedMaxGroups)
    return false;

  size_t offset = 0;
  std::array<uint8_t, kDrsDecodedMaxGroups> group_present{};
  for(int group = 0; group < kDrsDecodedMaxGroups; ++group)
    group_present[group] = payload[offset++];

  bool parsed_any = false;
  bool added_trigger = false;
  for(int group = 0; group < kDrsDecodedMaxGroups; ++group){
    if(!group_present[group])
      continue;

    std::array<uint32_t, kDrsPayloadChannels> ch_size{};
    for(int ch = 0; ch < kDrsPayloadChannels; ++ch){
      if(!readLe32(payload, offset, &ch_size[ch]))
	return parsed_any;
      offset += sizeof(uint32_t);
    }

    for(int ch = 0; ch < kDrsPayloadChannels; ++ch){
      const uint32_t samples = ch_size[ch];
      if(offset + static_cast<size_t>(samples) * sizeof(uint32_t) >
	 payload.size())
	return parsed_any;

      QVector<float> values;
      values.reserve(static_cast<int>(std::min<uint32_t>(
	samples, static_cast<uint32_t>(kDrsSamples))));
      for(uint32_t sample = 0; sample < samples; ++sample){
	const uint32_t adc = readLe32(payload.data() + offset);
	offset += sizeof(uint32_t);
	if(sample < kDrsSamples)
	  values.push_back(static_cast<float>(adc));
      }
      if(ch < kDrsChannels){
	appendTrace(traces,
		    QString("DRS%1 G%2 C%3").arg(board).arg(group).arg(ch),
		    std::move(values));
      }else if(!added_trigger){
	if(!values.isEmpty()){
	  appendTrace(traces,
		      QString("DRS%1 TR0").arg(board),
		      std::move(values));
	  added_trigger = true;
	}
      }
      parsed_any = true;
    }

    if(offset + sizeof(uint32_t) + sizeof(uint16_t) > payload.size())
      return parsed_any;
    const uint32_t trigger_time_tag = readLe32(payload.data() + offset);
    offset += sizeof(uint32_t);
    const uint16_t start_cell = readLe16(payload.data() + offset);
    offset += sizeof(uint16_t);
    if(notes){
      notes->append(QString("DRS%1 G%2 ttag=%3 start=%4")
		    .arg(board)
		    .arg(group)
		    .arg(trigger_time_tag)
		    .arg(start_cell));
    }
  }

  return parsed_any;
}

void decodePackedX742Channels(const uint8_t *raw,
			      std::array<QVector<float>, kDrsChannels> *out){
  if(!out)
    return;
  for(int sample = 0; sample < kDrsSamples; ++sample){
    const uint32_t w0 = readLe32(raw + (3 * sample + 0) * sizeof(uint32_t));
    const uint32_t w1 = readLe32(raw + (3 * sample + 1) * sizeof(uint32_t));
    const uint32_t w2 = readLe32(raw + (3 * sample + 2) * sizeof(uint32_t));

    float values[kDrsChannels] = {};
    values[0] = static_cast<float>(w0 & 0x00000FFFu);
    values[1] = static_cast<float>((w0 & 0x00FFF000u) >> 12);
    values[2] = static_cast<float>((w0 & 0xFF000000u) >> 24);
    values[2] += static_cast<float>((w1 & 0x0000000Fu) << 8);
    values[3] = static_cast<float>((w1 & 0x0000FFF0u) >> 4);
    values[4] = static_cast<float>((w1 & 0x0FFF0000u) >> 16);
    values[5] = static_cast<float>((w1 & 0xF0000000u) >> 28);
    values[5] += static_cast<float>((w2 & 0x000000FFu) << 4);
    values[6] = static_cast<float>((w2 & 0x000FFF00u) >> 8);
    values[7] = static_cast<float>((w2 & 0xFFF00000u) >> 20);

    for(int ch = 0; ch < kDrsChannels; ++ch)
      (*out)[ch].push_back(values[ch]);
  }
}

QVector<float> decodePackedX742Trigger(const uint8_t *raw){
  QVector<float> trigger;
  trigger.reserve(kDrsSamples);
  for(int chunk = 0; chunk < kDrsTriggerChunks; ++chunk){
    const uint32_t w0 = readLe32(raw + (3 * chunk + 0) * sizeof(uint32_t));
    const uint32_t w1 = readLe32(raw + (3 * chunk + 1) * sizeof(uint32_t));
    const uint32_t w2 = readLe32(raw + (3 * chunk + 2) * sizeof(uint32_t));

    float values[kDrsChannels] = {};
    values[0] = static_cast<float>(w0 & 0x00000FFFu);
    values[1] = static_cast<float>((w0 & 0x00FFF000u) >> 12);
    values[2] = static_cast<float>((w0 & 0xFF000000u) >> 24);
    values[2] += static_cast<float>((w1 & 0x0000000Fu) << 8);
    values[3] = static_cast<float>((w1 & 0x0000FFF0u) >> 4);
    values[4] = static_cast<float>((w1 & 0x0FFF0000u) >> 16);
    values[5] = static_cast<float>((w1 & 0xF0000000u) >> 28);
    values[5] += static_cast<float>((w2 & 0x000000FFu) << 4);
    values[6] = static_cast<float>((w2 & 0x000FFF00u) >> 8);
    values[7] = static_cast<float>((w2 & 0xFFF00000u) >> 20);

    for(int ch = 0; ch < kDrsChannels; ++ch)
      trigger.push_back(values[ch]);
  }
  return trigger;
}

bool parseCompactX742Payload(const std::vector<uint8_t> &payload,
			     int board,
			     const QString &correction_file,
			     uint32_t correction_frequency,
			     QVector<CalvisionMonitorTrace> *traces,
			     QStringList *notes){
  if(payload.size() < 9 * sizeof(uint32_t))
    return false;

  uint32_t magic = 0;
  uint32_t event_counter = 0;
  uint32_t trigger_time_tag = 0;
  uint32_t payload_size = 0;
  if(!readLe32(payload, 0, &magic) || magic != kDrsCompactPayloadMagic)
    return false;
  readLe32(payload, 6 * sizeof(uint32_t), &event_counter);
  readLe32(payload, 7 * sizeof(uint32_t), &trigger_time_tag);
  readLe32(payload, 8 * sizeof(uint32_t), &payload_size);

  const size_t raw_begin = 9 * sizeof(uint32_t);
  if(raw_begin >= payload.size())
    return false;
  const size_t raw_size =
    std::min<size_t>(payload_size, payload.size() - raw_begin);
  const uint8_t *raw = payload.data() + raw_begin;
  if(raw_size < 4 * sizeof(uint32_t))
    return false;

  const uint32_t header1 = readLe32(raw + sizeof(uint32_t));
  const uint32_t group_mask = readMsbField(header1, 30, 2);
  size_t offset = 4 * sizeof(uint32_t);
  bool parsed_any = false;
  DrsCorrectionTables correction_tables;
  const bool have_correction =
    loadCorrectionTables(correction_file, &correction_tables, notes);
  if(notes){
    notes->append(QString("DRS%1 compact evt=%2 ttag=%3")
		  .arg(board)
		  .arg(event_counter)
		  .arg(trigger_time_tag));
    if(have_correction){
      notes->append(QString("DRS%1 compact correction freq=%2")
		    .arg(board)
		    .arg(correction_frequency));
    }
  }

  bool added_trigger = false;
  for(int group = 0; group < kDrsCompactGroups; ++group){
    if(!(group_mask & (1u << group)))
      continue;
    if(offset + sizeof(uint32_t) > raw_size)
      return parsed_any;

    const uint32_t group_header = readLe32(raw + offset);
    offset += sizeof(uint32_t);
    const uint32_t start_cell = readMsbField(group_header, 2, 10);
    const uint32_t group_frequency = readMsbField(group_header, 14, 2);
    const uint32_t group_size_words = readMsbField(group_header, 20, 12);
    const bool trigger_digitized = readMsbField(group_header, 19, 1) == 1;
    const bool trigger_by_size =
      group_size_words >=
      static_cast<uint32_t>(2 + 3 * kDrsSamples + 3 * kDrsTriggerChunks);
    const bool trigger_present = trigger_digitized || trigger_by_size;

    const size_t channel_bytes =
      static_cast<size_t>(3 * kDrsSamples) * sizeof(uint32_t);
    if(offset + channel_bytes > raw_size)
      return parsed_any;

    if(traces){
      std::array<QVector<float>, kDrsChannels> channels;
      for(auto &channel: channels)
	channel.reserve(kDrsSamples);
      decodePackedX742Channels(raw + offset, &channels);
      if(have_correction){
	applyDrsCorrection(&channels,
			   correction_tables,
			   group,
			   group_frequency,
			   start_cell);
      }
      for(int ch = 0; ch < kDrsChannels; ++ch){
	appendTrace(traces,
		    QString("DRS%1 G%2 C%3%4")
		      .arg(board)
		      .arg(group)
		      .arg(ch)
		      .arg(have_correction ? " corr" : ""),
		    std::move(channels[ch]));
      }
    }
    offset += channel_bytes;

    if(trigger_present){
      const size_t trigger_bytes =
	static_cast<size_t>(3 * kDrsTriggerChunks) * sizeof(uint32_t);
      if(offset + trigger_bytes > raw_size)
	return parsed_any;
      if(!added_trigger){
	QVector<float> trigger = decodePackedX742Trigger(raw + offset);
	if(have_correction){
	  applyDrsTriggerCorrection(&trigger,
				    correction_tables,
				    group,
				    group_frequency,
				    start_cell);
	}
	appendTrace(traces,
		    QString("DRS%1 TR0%2")
		      .arg(board)
		      .arg(have_correction ? " corr" : ""),
		    std::move(trigger));
	added_trigger = true;
      }
      offset += trigger_bytes;
    }

    if(offset + sizeof(uint32_t) > raw_size)
      return parsed_any;
    const uint32_t group_trigger_time_tag =
      readMsbField(readLe32(raw + offset), 2, 30);
    offset += sizeof(uint32_t);
    if(notes){
      QString note = QString("DRS%1 G%2 ttag=%3 start=%4 size=%5 TRbit=%6")
		    .arg(board)
		    .arg(group)
		    .arg(group_trigger_time_tag)
		    .arg(start_cell)
		    .arg(group_size_words)
		    .arg(trigger_digitized ? 1 : 0);
      if(trigger_by_size && !trigger_digitized)
	note += " TR0-by-size";
      notes->append(note);
    }
    parsed_any = true;
  }

  return parsed_any;
}

bool parseDrsBlock(const std::vector<uint8_t> &block,
		   eudaq::EventSPC event,
		   QVector<CalvisionMonitorTrace> *traces,
		   QStringList *notes){
  if(block.size() < 4)
    return false;
  const size_t header_size = block[0];
  const size_t payload_begin = header_size + 1;
  if(payload_begin > block.size())
    return false;

  int board = -1;
  if(header_size >= 1)
    board = block[1];
  QString correction_file;
  uint32_t correction_frequency = 0;
  if(event && board >= 0){
    const std::string board_tag = "DRS_BOARD_" + std::to_string(board);
    correction_file = QString::fromStdString(
      event->GetTag(board_tag + "_CORRECTION_FILE"));
    correction_frequency = event->GetTag<uint32_t>(
      board_tag + "_CORRECTION_FREQ", 0);
  }
  const std::vector<uint8_t> payload(block.begin() + payload_begin,
				     block.end());
  if(parseCompactX742Payload(payload,
			     board,
			     correction_file,
			     correction_frequency,
			     traces,
			     notes))
    return true;
  return parseDecodedDrsPayload(payload, board, traces, notes);
}

bool parseFersSpectPayload(const std::vector<uint8_t> &payload,
			   CalvisionFersBoardEvent *out,
			   QStringList *notes){
  if(payload.size() != kFersSpectPayloadBytes &&
     payload.size() != kFersLegacySpectPayloadBytes){
    if(notes)
      notes->append(QString("FERS payload size %1 not spectrum size")
		    .arg(payload.size()));
    return false;
  }

  const uint8_t *data = payload.data();
  size_t offset = 0;
  auto need = [&](size_t count) {
    return offset + count <= payload.size();
  };
  auto read_u16 = [&]() {
    const uint16_t value = readLe16(data + offset);
    offset += sizeof(uint16_t);
    return value;
  };
  auto read_u32 = [&]() {
    const uint32_t value = readLe32(data + offset);
    offset += sizeof(uint32_t);
    return value;
  };
  auto read_u64 = [&]() {
    const uint64_t value = readLe64(data + offset);
    offset += sizeof(uint64_t);
    return value;
  };
  auto read_double = [&]() {
    const double value = readDoubleLE(data + offset);
    offset += sizeof(double);
    return value;
  };

  if(!need(2 * sizeof(double)))
    return false;
  read_double();
  read_double();

  const bool extended = payload.size() == kFersSpectPayloadBytes;
  if(extended){
    if(!need(2 * sizeof(uint64_t)))
      return false;
    read_u64();
    read_u64();
  }

  if(!need(3 * sizeof(uint64_t)))
    return false;
  out->trigger_id = read_u64();
  out->chmask = read_u64();
  read_u64();

  out->hg.clear();
  out->lg.clear();
  out->toa.clear();
  out->tot.clear();
  out->hg.reserve(kFersChannels);
  out->lg.reserve(kFersChannels);
  out->toa.reserve(kFersChannels);
  out->tot.reserve(kFersChannels);

  if(!need(kFersChannels * sizeof(uint16_t)))
    return false;
  for(int ch = 0; ch < kFersChannels; ++ch)
    out->hg.push_back(read_u16());

  if(!need(kFersChannels * sizeof(uint16_t)))
    return false;
  for(int ch = 0; ch < kFersChannels; ++ch)
    out->lg.push_back(read_u16());

  if(!need(kFersChannels * sizeof(uint32_t)))
    return false;
  for(int ch = 0; ch < kFersChannels; ++ch)
    out->toa.push_back(read_u32());

  if(!need(kFersChannels * sizeof(uint16_t)))
    return false;
  for(int ch = 0; ch < kFersChannels; ++ch)
    out->tot.push_back(read_u16());

  return true;
}

bool parseFersBlock(const std::vector<uint8_t> &block,
		    QVector<CalvisionFersBoardEvent> *fers_events,
		    QStringList *notes){
  if(block.size() < 1)
    return false;
  const size_t header_size = block[0];
  const size_t payload_begin = header_size + 1;
  if(header_size < 19 || payload_begin > block.size()){
    if(notes)
      notes->append("FERS block header too small");
    return false;
  }

  CalvisionFersBoardEvent fers;
  fers.board = block[1];
  fers.pid = (static_cast<int>(block[2]) << 8) | static_cast<int>(block[3]);
  fers.hv_vmon = readFloatBE(block.data() + 4);
  fers.hv_imon = readFloatBE(block.data() + 8);
  fers.temp_det = readFloatBE(block.data() + 12);
  fers.temp_fpga = readFloatBE(block.data() + 16);

  const std::vector<uint8_t> payload(block.begin() + payload_begin,
				     block.end());
  if(!parseFersSpectPayload(payload, &fers, notes))
    return false;

  if(notes){
    notes->append(QString("FERS%1 PID=%2 trig=%3")
		  .arg(fers.board)
		  .arg(fers.pid)
		  .arg(fers.trigger_id));
  }
  if(fers_events)
    fers_events->push_back(std::move(fers));
  return true;
}

void parseEventRecursive(eudaq::EventSPC event,
			 QVector<CalvisionMonitorTrace> *traces,
			 QVector<CalvisionFersBoardEvent> *fers_events,
			 QMap<int, quint32> *drs_tr0_threshold_dac,
			 QMap<int, quint32> *drs_tr0_dc_offset_dac,
			 QMap<int, quint32> *drs_channel_dc_offset_dac,
			 QStringList *notes){
  if(!event)
    return;

  const QString description =
    QString::fromStdString(event->GetDescription());
  if(description == "DRSProducer"){
    for(uint32_t block_id: event->GetBlockNumList()){
      const auto block = event->GetBlock(block_id);
      if(drs_tr0_threshold_dac && block.size() >= 2){
	const int board = block[1];
	const std::string tag = "DRS_BOARD_" + std::to_string(board)
	  + "_TR0_THRESHOLD_DAC";
	const uint32_t missing = std::numeric_limits<uint32_t>::max();
	const uint32_t threshold = event->GetTag<uint32_t>(tag, missing);
	if(threshold != missing)
	  drs_tr0_threshold_dac->insert(board, threshold);

	const std::string dc_tag = "DRS_BOARD_" + std::to_string(board)
	  + "_TR0_DC_OFFSET_DAC";
	const uint32_t dc_offset = event->GetTag<uint32_t>(dc_tag, missing);
	if(drs_tr0_dc_offset_dac && dc_offset != missing)
	  drs_tr0_dc_offset_dac->insert(board, dc_offset);

	if(drs_channel_dc_offset_dac){
	  for(int channel = 0; channel < kDrsDecodedMaxGroups * kDrsChannels;
	      ++channel){
	    const std::string channel_tag =
	      "DRS_BOARD_" + std::to_string(board) + "_CH_"
	      + std::to_string(channel) + "_DC_OFFSET_DAC";
	    const uint32_t channel_offset =
	      event->GetTag<uint32_t>(channel_tag, missing);
	    if(channel_offset != missing){
	      drs_channel_dc_offset_dac->insert(
		drsChannelMapKey(board, channel), channel_offset);
	    }
	  }
	}
      }
      parseDrsBlock(event->GetBlock(block_id), event, traces, notes);
    }
  }else if(description == "FERSProducer" && notes){
    int parsed = 0;
    for(uint32_t block_id: event->GetBlockNumList()){
      if(parseFersBlock(event->GetBlock(block_id), fers_events, notes))
	parsed++;
    }
    notes->append(QString("FERS parsed=%1/%2")
		  .arg(parsed)
		  .arg(event->GetNumBlock()));
  }

  for(auto subevent: event->GetSubEvents())
    parseEventRecursive(subevent, traces, fers_events,
			drs_tr0_threshold_dac,
			drs_tr0_dc_offset_dac,
			drs_channel_dc_offset_dac,
			notes);
}

eudaq::EventSP deserializeEvent(const QByteArray &bytes, QString *error){
  if(bytes.size() < static_cast<int>(sizeof(uint32_t))){
    if(error)
      *error = "dump file is too small";
    return nullptr;
  }

  try{
    const auto *begin =
      reinterpret_cast<const uint8_t *>(bytes.constData());
    eudaq::BufferSerializer buffer(begin, begin + bytes.size());
    uint32_t event_id = 0;
    buffer.PreRead(event_id);
    return eudaq::Factory<eudaq::Event>::MakeShared<eudaq::Deserializer&>(
      event_id, buffer);
  }catch(const std::exception &e){
    if(error)
      *error = e.what();
  }catch(...){
    if(error)
      *error = "unknown deserialization error";
  }
  return nullptr;
}

bool loadSnapshot(const QString &path, CalvisionMonitorSnapshot *snapshot,
		  QString *error){
  QFile file(path);
  if(!file.open(QIODevice::ReadOnly)){
    if(error)
      *error = "waiting for dump file: " + path;
    return false;
  }

  const QByteArray bytes = file.readAll();
  QFileInfo info(path);
  QString deserialize_error;
  eudaq::EventSP event = deserializeEvent(bytes, &deserialize_error);
  if(!event){
    if(error)
      *error = "could not read event dump: " + deserialize_error;
    return false;
  }

  CalvisionMonitorSnapshot out;
  out.run_n = event->GetRunN();
  out.event_n = event->GetEventN();
  out.trigger_n = event->GetTriggerN();
  out.file_size = info.size();
  out.file_time = info.lastModified();

  QStringList notes;
  parseEventRecursive(event, &out.traces, &out.fers_events,
		      &out.drs_tr0_threshold_dac,
		      &out.drs_tr0_dc_offset_dac,
		      &out.drs_channel_dc_offset_dac,
		      &notes);
  out.status = QString("Loaded %1 trace(s) from %2 byte dump")
		 .arg(out.traces.size())
		 .arg(out.file_size);

  if(snapshot)
    *snapshot = std::move(out);
  return true;
}

bool loadFersHistogramSnapshot(const QString &path,
			       CalvisionFersHistogramSnapshot *snapshot,
			       QString *error){
  QFile file(path);
  if(!file.open(QIODevice::ReadOnly)){
    if(error)
      *error = "waiting for FERS histogram file: " + path;
    return false;
  }

  const QByteArray bytes = file.readAll();
  QFileInfo info(path);
  const std::vector<uint8_t> data(
    reinterpret_cast<const uint8_t *>(bytes.constData()),
    reinterpret_cast<const uint8_t *>(bytes.constData()) + bytes.size());

  size_t offset = 0;
  auto read_u32 = [&]() {
    uint32_t value = 0;
    if(!readLe32(data, offset, &value))
      throw std::runtime_error("truncated u32");
    offset += sizeof(uint32_t);
    return value;
  };
  auto read_u64 = [&]() {
    uint64_t value = 0;
    if(!readLe64(data, offset, &value))
      throw std::runtime_error("truncated u64");
    offset += sizeof(uint64_t);
    return value;
  };

  try{
    const uint32_t magic = read_u32();
    const uint32_t version = read_u32();
    if(magic != kFersHistogramMagic ||
       version != kFersHistogramVersion){
      if(error)
	*error = "FERS histogram file format mismatch";
      return false;
    }

    CalvisionFersHistogramSnapshot out;
    out.run_n = read_u32();
    out.event_n = read_u32();
    out.trigger_n = read_u32();
    out.event_count = read_u64();
    out.fers_event_count = read_u64();
    out.queue_drop_count = read_u64();
    out.parse_error_count = read_u64();
    out.publish_count = read_u64();
    const uint32_t board_count = read_u32();
    const uint32_t kind_count = read_u32();
    const uint32_t channel_count = read_u32();
    std::array<uint32_t, kFersHistKinds> bins{};
    for(int kind = 0; kind < kFersHistKinds; ++kind)
      bins[static_cast<size_t>(kind)] = read_u32();

    if(kind_count != kFersHistKinds || channel_count != kFersChannels ||
       bins[0] != kFersHistBins || bins[1] != kFersHistBins ||
       bins[2] != kFersHistBins || bins[3] != kFersTotHistBins){
      if(error)
	*error = "FERS histogram dimensions mismatch";
      return false;
    }

    for(uint32_t b = 0; b < board_count; ++b){
      const int board = static_cast<int>(read_u32());
      read_u32();
      read_u64();
      out.boards.push_back(board);
      for(int kind = 0; kind < kFersHistKinds; ++kind){
	const int nbins = static_cast<int>(bins[static_cast<size_t>(kind)]);
	for(int channel = 0; channel < kFersChannels; ++channel){
	  CalvisionFersHistogramChannel hist;
	  hist.board = board;
	  hist.kind = kind;
	  hist.channel = channel;
	  hist.bins.reserve(nbins);
	  for(int bin = 0; bin < nbins; ++bin)
	    hist.bins.push_back(read_u32());
	  out.histograms.push_back(std::move(hist));
	}
      }
    }

    out.file_size = info.size();
    out.file_time = info.lastModified();
    out.status =
      QString("FERS histogram: %1 event(s), %2 FERS fragment(s), %3 board(s), drops=%4 errors=%5")
      .arg(out.event_count)
      .arg(out.fers_event_count)
      .arg(out.boards.size())
      .arg(out.queue_drop_count)
      .arg(out.parse_error_count);
    if(snapshot)
      *snapshot = std::move(out);
    return true;
  }catch(const std::exception &e){
    if(error)
      *error = "could not read FERS histogram file: " + QString(e.what());
  }
  return false;
}

QColor traceColor(int index){
  static const std::array<QColor, 12> colors = {
    QColor(31, 119, 180), QColor(255, 127, 14), QColor(44, 160, 44),
    QColor(214, 39, 40), QColor(148, 103, 189), QColor(140, 86, 75),
    QColor(227, 119, 194), QColor(127, 127, 127), QColor(188, 189, 34),
    QColor(23, 190, 207), QColor(57, 59, 121), QColor(82, 84, 163)
  };
  return colors[static_cast<size_t>(index) % colors.size()];
}

QString axisNumber(double value){
  const double abs_value = std::abs(value);
  if(abs_value >= 100.0 || std::abs(value - std::round(value)) < 1e-6)
    return QString::number(value, 'f', 0);
  if(abs_value >= 10.0)
    return QString::number(value, 'f', 1);
  return QString::number(value, 'f', 2);
}

void drawPlotGrid(QPainter &painter,
		  const QRectF &plot_rect,
		  double x_min,
		  double x_max,
		  double y_min,
		  double y_max,
		  const QString &x_title,
		  const QString &y_title = QString()){
  constexpr int x_ticks = 6;
  constexpr int y_ticks = 5;

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, false);
  painter.setPen(QPen(QColor(232, 232, 232), 1));
  for(int i = 0; i < x_ticks; ++i){
    const double fraction = x_ticks > 1
      ? static_cast<double>(i) / static_cast<double>(x_ticks - 1)
      : 0.0;
    const double x = plot_rect.left() + fraction * plot_rect.width();
    painter.drawLine(QPointF(x, plot_rect.top()),
		     QPointF(x, plot_rect.bottom()));
  }
  for(int i = 0; i < y_ticks; ++i){
    const double fraction = y_ticks > 1
      ? static_cast<double>(i) / static_cast<double>(y_ticks - 1)
      : 0.0;
    const double y = plot_rect.bottom() - fraction * plot_rect.height();
    painter.drawLine(QPointF(plot_rect.left(), y),
		     QPointF(plot_rect.right(), y));
  }

  painter.setPen(QPen(QColor(120, 120, 120), 1));
  painter.drawRect(plot_rect);
  painter.setPen(QColor(80, 80, 80));
  for(int i = 0; i < x_ticks; ++i){
    const double fraction = x_ticks > 1
      ? static_cast<double>(i) / static_cast<double>(x_ticks - 1)
      : 0.0;
    const double x = plot_rect.left() + fraction * plot_rect.width();
    const double value = x_min + fraction * (x_max - x_min);
    painter.drawLine(QPointF(x, plot_rect.bottom()),
		     QPointF(x, plot_rect.bottom() + 4));
    painter.drawText(QRectF(x - 34, plot_rect.bottom() + 6, 68, 16),
		     Qt::AlignHCenter | Qt::AlignTop,
		     axisNumber(value));
  }
  for(int i = 0; i < y_ticks; ++i){
    const double fraction = y_ticks > 1
      ? static_cast<double>(i) / static_cast<double>(y_ticks - 1)
      : 0.0;
    const double y = plot_rect.bottom() - fraction * plot_rect.height();
    const double value = y_min + fraction * (y_max - y_min);
    painter.drawLine(QPointF(plot_rect.left() - 4, y),
		     QPointF(plot_rect.left(), y));
    painter.drawText(QRectF(2, y - 8, plot_rect.left() - 8, 16),
		     Qt::AlignRight | Qt::AlignVCenter,
		     axisNumber(value));
  }
  painter.drawText(QRectF(plot_rect.left(),
			  plot_rect.bottom() + 22,
			  plot_rect.width(),
			  16),
		   Qt::AlignHCenter | Qt::AlignTop,
		   x_title);
  if(!y_title.isEmpty()){
    painter.save();
    painter.translate(13.0, plot_rect.center().y());
    painter.rotate(-90.0);
    painter.drawText(QRectF(-plot_rect.height() / 2.0, -8.0,
			   plot_rect.height(), 16.0),
		     Qt::AlignHCenter | Qt::AlignVCenter,
		     y_title);
    painter.restore();
  }
  painter.restore();
}

} // namespace

class CalvisionWaveformPlot : public QWidget {
public:
  explicit CalvisionWaveformPlot(QWidget *parent = nullptr)
    : QWidget(parent),
      m_voltage_mode(false) {
    setMinimumHeight(360);
    setAutoFillBackground(true);
  }

  void setSnapshot(const CalvisionMonitorSnapshot &snapshot){
    m_snapshot = snapshot;
    update();
  }

  void setVoltageMode(bool enabled){
    if(m_voltage_mode == enabled)
      return;
    m_voltage_mode = enabled;
    update();
  }

private:
  float tr0ThresholdMv(uint32_t threshold_dac) const{
    return (static_cast<float>(threshold_dac) - kDrsTr0ThresholdZeroDac) /
      (kDrsTr0ThresholdDacPerMv * kDrsTr0ConnectorAttenuation);
  }

  float tr0CenterMv(int board) const{
    const uint32_t dc_dac = std::min<uint32_t>(
      m_snapshot.drs_tr0_dc_offset_dac.value(board, 32768u), 65535u);
    return -0.5f * kDrsTr0FullScaleMv
      + static_cast<float>(dc_dac) * kDrsTr0FullScaleMv / kDrsDacMaximum;
  }

  float displaySample(const CalvisionMonitorTrace &trace, float adc) const{
    if(!m_voltage_mode)
      return adc;

    const int board = traceBoard(trace.label);
    if(traceIsTr0(trace.label)){
      const float range_low = tr0CenterMv(board)
        - 0.5f * kDrsTr0FullScaleMv;
      return range_low + adc * kDrsTr0FullScaleMv / kDrsAdcMaximum;
    }

    const int channel = traceChannel(trace.label);
    const uint32_t dc_dac = std::min<uint32_t>(
      m_snapshot.drs_channel_dc_offset_dac.value(
	 drsChannelMapKey(board, channel), 32768u), 65535u);
    const float center_mv = -0.5f * kDrsChannelFullScaleMv
      + static_cast<float>(dc_dac) * kDrsChannelFullScaleMv /
	kDrsDacMaximum;
    const float range_low = center_mv - 0.5f * kDrsChannelFullScaleMv;
    return range_low + adc * kDrsChannelFullScaleMv / kDrsAdcMaximum;
  }

  float thresholdGuideValue(int board, uint32_t threshold_dac) const{
    const float threshold_mv = tr0ThresholdMv(threshold_dac);
    if(m_voltage_mode)
      return threshold_mv;
    const float range_low = tr0CenterMv(board)
      - 0.5f * kDrsTr0FullScaleMv;
    return (threshold_mv - range_low) * kDrsAdcMaximum /
      kDrsTr0FullScaleMv;
  }

protected:
  void paintEvent(QPaintEvent *) override{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(255, 255, 255));
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF plot_rect =
	      rect().adjusted(72, 16, -18, -54);
    painter.setPen(QPen(QColor(210, 210, 210), 1));
    painter.drawRect(plot_rect);

    if(m_snapshot.traces.isEmpty()){
      painter.setPen(QColor(80, 80, 80));
      painter.drawText(rect(), Qt::AlignCenter,
		       "Waiting for latest coDAQ event dump");
      return;
    }

    float min_value = std::numeric_limits<float>::max();
    float max_value = std::numeric_limits<float>::lowest();
    int max_samples = 0;
    QMap<int, float> threshold_guides;
    QSet<int> selected_tr0_boards;
    for(const auto &trace: m_snapshot.traces){
      if(traceIsTr0(trace.label))
	selected_tr0_boards.insert(traceBoard(trace.label));
    }
    for(auto threshold_it = m_snapshot.drs_tr0_threshold_dac.constBegin();
	threshold_it != m_snapshot.drs_tr0_threshold_dac.constEnd();
	++threshold_it){
      if(!selected_tr0_boards.contains(threshold_it.key()))
	continue;
      const uint32_t dac = std::min<uint32_t>(threshold_it.value(), 65535u);
      const float guide = thresholdGuideValue(threshold_it.key(), dac);
      threshold_guides.insert(threshold_it.key(), guide);
      min_value = std::min(min_value, guide);
      max_value = std::max(max_value, guide);
    }
    for(const auto &trace: m_snapshot.traces){
      max_samples = std::max(max_samples, trace.samples.size());
      for(float value: trace.samples){
	const float display_value = displaySample(trace, value);
	min_value = std::min(min_value, display_value);
	max_value = std::max(max_value, display_value);
      }
    }
    if(!(min_value < max_value)){
      min_value -= 1.0f;
      max_value += 1.0f;
    }
    const float y_padding = (max_value - min_value) * 0.05f;
    min_value -= y_padding;
    max_value += y_padding;
    if(max_samples < 2)
      max_samples = 2;

    drawPlotGrid(painter,
		 plot_rect,
		 0.0,
		 static_cast<double>(max_samples - 1),
		 static_cast<double>(min_value),
		 static_cast<double>(max_value),
		 "sample",
		 m_voltage_mode ? "DRS input voltage (mV)" : "ADC count");

    int threshold_label_row = 0;
    for(auto it = threshold_guides.constBegin();
	it != threshold_guides.constEnd(); ++it){
      const float guide = it.value();
      const double fraction =
	(guide - min_value) / (max_value - min_value);
      const double y = plot_rect.bottom() - fraction * plot_rect.height();
      painter.setPen(QPen(QColor(210, 45, 45), 1.4, Qt::DashLine));
      painter.drawLine(QPointF(plot_rect.left(), y),
		       QPointF(plot_rect.right(), y));
      const uint32_t dac = m_snapshot.drs_tr0_threshold_dac.value(it.key());
      const QString label =
	QString("DRS%1 TR0 threshold %2 %3 (DAC %4)")
	  .arg(it.key())
	  .arg(guide, 0, 'f', 1)
	  .arg(m_voltage_mode ? "mV" : "ADC")
	  .arg(dac);
      painter.setPen(QColor(170, 30, 30));
      painter.drawText(
	QRectF(plot_rect.left() + 6,
	       y - 18 - threshold_label_row * 16,
	       plot_rect.width() - 12,
	       16),
	Qt::AlignRight | Qt::AlignVCenter,
	label);
      ++threshold_label_row;
    }

    const int n_traces = m_snapshot.traces.size();
    for(int trace_index = 0; trace_index < n_traces; ++trace_index){
      const auto &trace = m_snapshot.traces[trace_index];
      if(trace.samples.size() < 2)
	continue;

      QPolygonF polyline;
      polyline.reserve(trace.samples.size());
      const double x_scale = plot_rect.width() /
	static_cast<double>(std::max(1, trace.samples.size() - 1));
      for(int i = 0; i < trace.samples.size(); ++i){
	const double x = plot_rect.left() + i * x_scale;
	const float display_value = displaySample(trace, trace.samples[i]);
	const double fraction =
	  (display_value - min_value) / (max_value - min_value);
	const double y = plot_rect.bottom() - fraction * plot_rect.height();
	polyline << QPointF(x, y);
      }
      painter.setPen(QPen(traceColor(trace_index), 1.2));
      painter.drawPolyline(polyline);
    }

    const int legend_rows = std::min(n_traces, kMaxLegendRows);
    for(int i = 0; i < legend_rows; ++i){
      const int y = static_cast<int>(plot_rect.top()) + 18 + i * 16;
      painter.setPen(QPen(traceColor(i), 2));
      painter.drawLine(static_cast<int>(plot_rect.left()) + 8, y,
		       static_cast<int>(plot_rect.left()) + 28, y);
      painter.setPen(QColor(40, 40, 40));
      painter.drawText(static_cast<int>(plot_rect.left()) + 34, y + 5,
		       drsTraceDisplayLabel(m_snapshot.traces[i].label));
    }
    if(m_snapshot.traces.size() > kMaxLegendRows){
      painter.setPen(QColor(80, 80, 80));
      painter.drawText(plot_rect.adjusted(0, 0, -6, -6),
		       Qt::AlignBottom | Qt::AlignRight,
		       QString("%1 selected trace(s)").arg(m_snapshot.traces.size()));
    }
  }

private:
  CalvisionMonitorSnapshot m_snapshot;
  bool m_voltage_mode;
};

class CalvisionHistogramPlot : public QWidget {
public:
  explicit CalvisionHistogramPlot(QWidget *parent = nullptr)
    : QWidget(parent),
      m_bins(kFersHistBins) {
    setMinimumHeight(280);
    setAutoFillBackground(true);
  }

  void setHistograms(const QVector<CalvisionMonitorTrace> &histograms,
		     int bins,
		     const QString &title){
    m_histograms = histograms;
    m_bins = std::max(1, bins);
    m_title = title;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(255, 255, 255));
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF plot_rect = rect().adjusted(58, 28, -18, -54);
    painter.setPen(QPen(QColor(210, 210, 210), 1));
    painter.drawRect(plot_rect);
    painter.setPen(QColor(40, 40, 40));
    painter.drawText(QRectF(0, 4, width(), 20),
		     Qt::AlignCenter,
		     m_title);

    if(m_histograms.isEmpty()){
      painter.setPen(QColor(80, 80, 80));
      painter.drawText(rect(), Qt::AlignCenter,
		       "No selected FERS histogram data yet");
      return;
    }

    float max_count = 0.0f;
    for(const auto &hist: m_histograms){
      for(float count: hist.samples)
	max_count = std::max(max_count, count);
    }
    if(max_count <= 0.0f)
      max_count = 1.0f;

    int max_bins = std::max(2, m_bins);
    for(const auto &hist: m_histograms)
      max_bins = std::max(max_bins, hist.samples.size());
    drawPlotGrid(painter,
		 plot_rect,
		 0.0,
		 static_cast<double>(max_bins - 1),
		 0.0,
		 static_cast<double>(max_count),
		 "bin");

    const int n_hist = m_histograms.size();
    for(int hist_index = 0; hist_index < n_hist; ++hist_index){
      const auto &hist = m_histograms[hist_index];
      if(hist.samples.size() < 2)
	continue;
      QPolygonF polyline;
      polyline.reserve(hist.samples.size());
      const double x_scale = plot_rect.width() /
	static_cast<double>(std::max(1, hist.samples.size() - 1));
      for(int i = 0; i < hist.samples.size(); ++i){
	const double x = plot_rect.left() + i * x_scale;
	const double y = plot_rect.bottom() -
	  (hist.samples[i] / max_count) * plot_rect.height();
	polyline << QPointF(x, y);
      }
      painter.setPen(QPen(traceColor(hist_index), 1.2));
      painter.drawPolyline(polyline);
    }

    const int legend_rows = std::min(n_hist, kMaxLegendRows);
    for(int i = 0; i < legend_rows; ++i){
      const int y = static_cast<int>(plot_rect.top()) + 18 + i * 16;
      painter.setPen(QPen(traceColor(i), 2));
      painter.drawLine(static_cast<int>(plot_rect.left()) + 8, y,
		       static_cast<int>(plot_rect.left()) + 28, y);
      painter.setPen(QColor(40, 40, 40));
      painter.drawText(static_cast<int>(plot_rect.left()) + 34, y + 5,
		       m_histograms[i].label);
    }
    if(m_histograms.size() > kMaxLegendRows){
      painter.setPen(QColor(80, 80, 80));
      painter.drawText(plot_rect.adjusted(0, 0, -6, -6),
		       Qt::AlignBottom | Qt::AlignRight,
		       QString("%1 selected histogram(s)")
		       .arg(m_histograms.size()));
    }
  }

private:
  QVector<CalvisionMonitorTrace> m_histograms;
  int m_bins;
  QString m_title;
};

CalvisionMonitorReader::CalvisionMonitorReader(QObject *parent)
  : QObject(parent),
    m_last_size(-1),
    m_timer(nullptr),
    m_stopping(false) {
}

void CalvisionMonitorReader::start(){
  if(m_timer)
    return;
  m_timer = new QTimer(this);
  m_timer->setInterval(1000);
  connect(m_timer, &QTimer::timeout, this, &CalvisionMonitorReader::poll);
  m_timer->start();
  poll();
}

void CalvisionMonitorReader::stop(){
  m_stopping = true;
  if(m_timer)
    m_timer->stop();
}

void CalvisionMonitorReader::setDumpPath(const QString &path){
  const QString trimmed = path.trimmed().isEmpty() ? kDefaultDumpPath
						   : path.trimmed();
  if(trimmed == m_dump_path)
    return;
  m_dump_path = trimmed;
  m_last_modified = QDateTime();
  m_last_size = -1;
  poll();
}

void CalvisionMonitorReader::poll(){
  if(m_stopping || m_dump_path.isEmpty())
    return;

  QFileInfo info(m_dump_path);
  if(!info.exists() || info.size() <= 0){
    emit statusReady("Waiting for latest event dump: " + m_dump_path);
    return;
  }
  if(info.lastModified() == m_last_modified && info.size() == m_last_size)
    return;

  CalvisionMonitorSnapshot snapshot;
  QString error;
  if(loadSnapshot(m_dump_path, &snapshot, &error)){
    m_last_modified = info.lastModified();
    m_last_size = info.size();
    emit snapshotReady(snapshot);
  }else{
    emit statusReady(error);
  }
}

CalvisionFersHistogramReader::CalvisionFersHistogramReader(QObject *parent)
  : QObject(parent),
    m_last_size(-1),
    m_timer(nullptr),
    m_stopping(false) {
}

void CalvisionFersHistogramReader::start(){
  if(m_timer)
    return;
  m_timer = new QTimer(this);
  m_timer->setInterval(1000);
  connect(m_timer, &QTimer::timeout,
	  this, &CalvisionFersHistogramReader::poll);
  m_timer->start();
  poll();
}

void CalvisionFersHistogramReader::stop(){
  m_stopping = true;
  if(m_timer)
    m_timer->stop();
}

void CalvisionFersHistogramReader::setHistogramPath(const QString &path){
  const QString trimmed =
    path.trimmed().isEmpty() ? kDefaultFersHistogramPath : path.trimmed();
  if(trimmed == m_histogram_path)
    return;
  m_histogram_path = trimmed;
  m_last_modified = QDateTime();
  m_last_size = -1;
  poll();
}

void CalvisionFersHistogramReader::poll(){
  if(m_stopping || m_histogram_path.isEmpty())
    return;

  QFileInfo info(m_histogram_path);
  if(!info.exists() || info.size() <= 0){
    emit statusReady("Waiting for FERS histogram file: " + m_histogram_path);
    return;
  }
  if(info.lastModified() == m_last_modified && info.size() == m_last_size)
    return;

  CalvisionFersHistogramSnapshot snapshot;
  QString error;
  if(loadFersHistogramSnapshot(m_histogram_path, &snapshot, &error)){
    m_last_modified = info.lastModified();
    m_last_size = info.size();
    emit histogramReady(snapshot);
  }else{
    emit statusReady(error);
  }
}

CalvisionMonitorTab::CalvisionMonitorTab(QWidget *parent)
  : QWidget(parent),
    m_path(new QLineEdit(this)),
    m_histogram_path(new QLineEdit(this)),
    m_event_label(new QLabel("Run --  Event --  Trigger --", this)),
    m_status_label(new QLabel("Waiting for latest event dump", this)),
    m_tabs(new QTabWidget(this)),
    m_drs_page(new QWidget(m_tabs)),
    m_trace_board_widget(new QWidget(m_drs_page)),
    m_trace_board_layout(new QGridLayout(m_trace_board_widget)),
    m_trace_scroll(new QScrollArea(this)),
    m_trace_widget(new QWidget(m_trace_scroll)),
    m_trace_layout(new QGridLayout(m_trace_widget)),
    m_drs_voltage_check(new QCheckBox("Voltage (mV)", m_drs_page)),
    m_plot(new CalvisionWaveformPlot(this)),
    m_fers_page(new QWidget(m_tabs)),
    m_fers_status_label(new QLabel("FERS histograms waiting for latest event", m_fers_page)),
    m_fers_reset_button(new QPushButton("Reset FERS Histograms", m_fers_page)),
    m_fers_all_check(new QCheckBox("All FERS channels", m_fers_page)),
    m_fers_board_widget(new QWidget(m_fers_page)),
    m_fers_board_layout(new QGridLayout(m_fers_board_widget)),
    m_fers_hist_tabs(new QTabWidget(m_fers_page)),
    m_fers_hg_plot(new CalvisionHistogramPlot(m_fers_hist_tabs)),
    m_fers_lg_plot(new CalvisionHistogramPlot(m_fers_hist_tabs)),
    m_fers_toa_plot(new CalvisionHistogramPlot(m_fers_hist_tabs)),
    m_fers_tot_plot(new CalvisionHistogramPlot(m_fers_hist_tabs)),
    m_reader(new CalvisionMonitorReader),
    m_thread(new QThread(this)),
    m_histogram_reader(new CalvisionFersHistogramReader),
    m_histogram_thread(new QThread(this)),
    m_have_snapshot(false),
    m_have_fers_histogram(false),
    m_updating_trace_controls(false),
    m_updating_fers_controls(false) {
  qRegisterMetaType<CalvisionMonitorTrace>("CalvisionMonitorTrace");
  qRegisterMetaType<CalvisionFersBoardEvent>("CalvisionFersBoardEvent");
  qRegisterMetaType<CalvisionMonitorSnapshot>("CalvisionMonitorSnapshot");
  qRegisterMetaType<CalvisionFersHistogramChannel>(
    "CalvisionFersHistogramChannel");
  qRegisterMetaType<CalvisionFersHistogramSnapshot>(
    "CalvisionFersHistogramSnapshot");

  auto layout = new QVBoxLayout(this);
  auto form = new QFormLayout();
  m_path->setText(kDefaultDumpPath);
  m_path->setToolTip(
    "Latest native coDAQ event dump written by FERSDataCollector at 1 Hz.");
  form->addRow("Dump file", m_path);
  m_histogram_path->setText(kDefaultFersHistogramPath);
  m_histogram_path->setToolTip(
    "Full-rate FERS histogram snapshot written by FERSDataCollector.");
  form->addRow("FERS histogram", m_histogram_path);
  layout->addLayout(form);
  layout->addWidget(m_event_label);
  layout->addWidget(m_status_label);

  auto drs_layout = new QVBoxLayout(m_drs_page);
  auto drs_options_layout = new QHBoxLayout();
  m_drs_voltage_check->setChecked(false);
  m_drs_voltage_check->setToolTip(
    "Toggle the DRS waveform Y axis between ADC counts and millivolts. "
    "TR0 is shown after its onboard x1/2 attenuation (the voltage seen by "
    "the DRS4), using a 1 V full-scale range.");
  drs_options_layout->addWidget(m_drs_voltage_check);
  drs_options_layout->addStretch(1);
  drs_layout->addLayout(drs_options_layout);
  auto display_layout = new QHBoxLayout();
  auto selector_layout = new QVBoxLayout();
  selector_layout->addWidget(new QLabel("Boards", m_drs_page));
  m_trace_board_layout->setContentsMargins(0, 0, 0, 0);
  m_trace_board_layout->setHorizontalSpacing(8);
  m_trace_board_layout->setVerticalSpacing(2);
  selector_layout->addWidget(m_trace_board_widget);
  selector_layout->addWidget(new QLabel("TR0", m_drs_page));
  m_trace_layout->setContentsMargins(4, 4, 4, 4);
  m_trace_layout->setHorizontalSpacing(10);
  m_trace_layout->setVerticalSpacing(2);
  m_trace_scroll->setWidget(m_trace_widget);
  m_trace_scroll->setWidgetResizable(true);
  m_trace_scroll->setMinimumWidth(260);
  m_trace_scroll->setMaximumWidth(360);
  m_trace_scroll->setToolTip(
    "Select trigger waveforms. Use each board's Channels button for DRS channels.");
  selector_layout->addWidget(m_trace_scroll, 1);
  display_layout->addLayout(selector_layout);
  display_layout->addWidget(m_plot, 1);
  drs_layout->addLayout(display_layout, 1);

  auto fers_layout = new QVBoxLayout(m_fers_page);
  auto fers_top_layout = new QHBoxLayout();
  m_fers_all_check->setChecked(true);
  m_fers_all_check->setTristate(true);
  makeSelectionControl(m_fers_all_check);
  m_fers_all_check->setToolTip(
    "Enable or disable every FERS board/channel in the histogram plots.");
  fers_top_layout->addWidget(m_fers_all_check);
  fers_top_layout->addWidget(m_fers_reset_button);
  fers_top_layout->addStretch(1);
  fers_layout->addLayout(fers_top_layout);
  m_fers_status_label->setWordWrap(true);
  fers_layout->addWidget(m_fers_status_label);

  auto fers_selector_layout = new QGridLayout();
  fers_selector_layout->addWidget(new QLabel("Boards", m_fers_page), 0, 0);
  m_fers_board_layout->setContentsMargins(0, 0, 0, 0);
  m_fers_board_layout->setHorizontalSpacing(8);
  m_fers_board_layout->setVerticalSpacing(4);
  fers_selector_layout->addWidget(m_fers_board_widget, 0, 1);
  fers_layout->addLayout(fers_selector_layout);

  auto add_hist_page = [this](CalvisionHistogramPlot *plot,
			      const QString &title) {
    auto page = new QWidget(m_fers_hist_tabs);
    auto page_layout = new QVBoxLayout(page);
    page_layout->setContentsMargins(0, 0, 0, 0);
    page_layout->addWidget(plot);
    m_fers_hist_tabs->addTab(page, title);
  };
  add_hist_page(m_fers_hg_plot, "HG Histogram");
  add_hist_page(m_fers_lg_plot, "LG Histogram");
  add_hist_page(m_fers_toa_plot, "TOA Histogram");
  add_hist_page(m_fers_tot_plot, "TOT Histogram");
  fers_layout->addWidget(m_fers_hist_tabs, 1);

  m_tabs->addTab(m_drs_page, "DRS Waveforms");
  m_tabs->addTab(m_fers_page, "FERS Histograms");
  layout->addWidget(m_tabs, 1);

  m_status_label->setWordWrap(true);

  connect(m_fers_all_check, &QCheckBox::stateChanged, this, [this](int state) {
    if(m_updating_fers_controls)
      return;
    QSignalBlocker all_blocker(m_fers_all_check);
    m_updating_fers_controls = true;
    const bool enabled = state != Qt::Unchecked;
    for(int board: m_fers_board_checks.keys())
      setFersBoardChannels(board, enabled);
    m_updating_fers_controls = false;
    syncFersControls();
    redrawFersHistograms();
  });
  connect(m_fers_reset_button, &QPushButton::clicked,
	  this, &CalvisionMonitorTab::resetFersHistograms);
  connect(m_drs_voltage_check, &QCheckBox::toggled,
	  m_plot, &CalvisionWaveformPlot::setVoltageMode);

  m_reader->moveToThread(m_thread);
  m_histogram_reader->moveToThread(m_histogram_thread);
  connect(m_thread, &QThread::started,
	  m_reader, &CalvisionMonitorReader::start);
  connect(m_thread, &QThread::finished,
	  m_reader, &QObject::deleteLater);
  connect(m_histogram_thread, &QThread::started,
	  m_histogram_reader, &CalvisionFersHistogramReader::start);
  connect(m_histogram_thread, &QThread::finished,
	  m_histogram_reader, &QObject::deleteLater);
  connect(this, &CalvisionMonitorTab::dumpPathChanged,
	  m_reader, &CalvisionMonitorReader::setDumpPath);
  connect(this, &CalvisionMonitorTab::histogramPathChanged,
	  m_histogram_reader, &CalvisionFersHistogramReader::setHistogramPath);
  connect(m_reader, &CalvisionMonitorReader::snapshotReady,
	  this, &CalvisionMonitorTab::handleSnapshot);
  connect(m_reader, &CalvisionMonitorReader::statusReady,
	  this, &CalvisionMonitorTab::handleStatus);
  connect(m_histogram_reader, &CalvisionFersHistogramReader::histogramReady,
	  this, &CalvisionMonitorTab::handleFersHistogramSnapshot);
  connect(m_histogram_reader, &CalvisionFersHistogramReader::statusReady,
	  this, &CalvisionMonitorTab::handleFersHistogramStatus);
  connect(m_path, &QLineEdit::editingFinished, this, [this]() {
    setDumpPath(m_path->text());
  });
  connect(m_histogram_path, &QLineEdit::editingFinished, this, [this]() {
    setHistogramPath(m_histogram_path->text());
  });

  m_thread->start();
  m_histogram_thread->start();
  emit dumpPathChanged(m_path->text());
  emit histogramPathChanged(m_histogram_path->text());
}

CalvisionMonitorTab::~CalvisionMonitorTab(){
  if(m_thread && m_thread->isRunning()){
    QMetaObject::invokeMethod(m_reader, "stop", Qt::BlockingQueuedConnection);
    m_thread->quit();
    m_thread->wait();
  }
  if(m_histogram_thread && m_histogram_thread->isRunning()){
    QMetaObject::invokeMethod(m_histogram_reader, "stop",
			      Qt::BlockingQueuedConnection);
    m_histogram_thread->quit();
    m_histogram_thread->wait();
  }
}

void CalvisionMonitorTab::setDumpPath(const QString &path){
  const QString trimmed = path.trimmed().isEmpty() ? kDefaultDumpPath
						   : path.trimmed();
  if(m_path->text() == trimmed)
    return;
  m_path->setText(trimmed);
  emit dumpPathChanged(trimmed);
}

void CalvisionMonitorTab::setHistogramPath(const QString &path){
  const QString trimmed =
    path.trimmed().isEmpty() ? kDefaultFersHistogramPath : path.trimmed();
  if(m_histogram_path->text() == trimmed)
    return;
  m_histogram_path->setText(trimmed);
  emit histogramPathChanged(trimmed);
}

void CalvisionMonitorTab::handleSnapshot(
  const CalvisionMonitorSnapshot &snapshot){
  m_last_snapshot = snapshot;
  updateTraceControls(m_last_snapshot);
  m_have_snapshot = true;
  m_event_label->setText(QString("Run %1  Event %2  Trigger %3  %4")
			 .arg(snapshot.run_n)
			 .arg(snapshot.event_n)
			 .arg(snapshot.trigger_n)
			 .arg(snapshot.file_time.toString("HH:mm:ss")));
  redrawSelectedSnapshot();
}

void CalvisionMonitorTab::handleFersHistogramSnapshot(
  const CalvisionFersHistogramSnapshot &snapshot){
  m_last_fers_histogram = snapshot;
  m_have_fers_histogram = true;
  for(int kind = 0; kind < kFersHistKinds; ++kind)
    g_fers_histograms[kind].clear();

  for(const auto &hist: snapshot.histograms){
    if(hist.kind < 0 || hist.kind >= kFersHistKinds ||
       hist.board < 0 || hist.channel < 0 || hist.channel >= kFersChannels)
      continue;
    QVector<uint32_t> &target =
      g_fers_histograms[hist.kind][fersHistKey(hist.board, hist.channel)];
    target.clear();
    target.reserve(hist.bins.size());
    for(quint32 count: hist.bins)
      target.push_back(static_cast<uint32_t>(count));
  }

  updateFersControls(snapshot.boards);
  redrawFersHistograms();
}

void CalvisionMonitorTab::handleStatus(const QString &status){
  m_status_label->setText(status);
}

void CalvisionMonitorTab::handleFersHistogramStatus(const QString &status){
  m_fers_status_label->setText(status);
}

void CalvisionMonitorTab::updateTraceControls(
  const CalvisionMonitorSnapshot &snapshot){
  QSet<int> boards;
  QSet<QString> tr0_labels;
  for(const auto &trace: snapshot.traces){
    const int board = traceBoard(trace.label);
    if(board >= 0)
      boards.insert(board);
    if(traceIsTr0(trace.label))
      tr0_labels.insert(trace.label);
  }

  bool rebuild = boards.size() != m_trace_board_checks.size() ||
    tr0_labels.size() != m_trace_checks.size();
  if(!rebuild){
    for(int board: boards){
      if(!m_trace_board_checks.contains(board)){
	rebuild = true;
	break;
      }
    }
  }
  if(!rebuild){
    for(const QString &label: tr0_labels){
      if(!m_trace_checks.contains(label)){
	rebuild = true;
	break;
      }
    }
  }

  for(auto it = m_trace_channel_dialogs.begin();
      it != m_trace_channel_dialogs.end();){
    QSet<int> dialog_channels;
    for(int channel: m_trace_channel_dialog_checks.value(it.key()).keys())
      dialog_channels.insert(channel);
    if(boards.contains(it.key()) &&
       dialog_channels == availableDrsChannels(it.key())){
      ++it;
      continue;
    }
    if(it.value()){
      it.value()->hide();
      it.value()->deleteLater();
    }
    m_trace_channel_dialog_checks.remove(it.key());
    m_trace_channel_dialog_group_checks.remove(it.key());
    it = m_trace_channel_dialogs.erase(it);
  }

  if(!rebuild)
    return;

  m_updating_trace_controls = true;

  QMap<int, QSet<int> > previous_channels = m_drs_enabled_channels;
  QSet<QString> previous_tr0 = m_drs_enabled_tr0_labels;
  QSet<QString> previous_tr0_labels;
  for(auto it = m_trace_checks.constBegin();
      it != m_trace_checks.constEnd(); ++it)
    previous_tr0_labels.insert(it.key());

  clearLayoutWidgets(m_trace_layout, m_trace_widget);
  m_trace_checks.clear();
  clearLayoutWidgets(m_trace_board_layout, m_trace_board_widget);
  m_trace_board_checks.clear();
  m_trace_channel_buttons.clear();
  m_drs_enabled_channels.clear();

  QList<int> board_list = boards.values();
  std::sort(board_list.begin(), board_list.end());

  for(int index = 0; index < board_list.size(); ++index){
    const int board = board_list[index];
    if(previous_channels.contains(board))
      m_drs_enabled_channels.insert(board, previous_channels.value(board));
    ensureDrsBoardChannels(board);

    auto checkbox = new QCheckBox(QString("DRS%1").arg(board),
				  m_trace_board_widget);
    checkbox->setTristate(true);
    makeSelectionControl(checkbox);
    checkbox->setToolTip(
      QString("Check to draw all DRS channels from board %1; "
	      "uncheck to hide the board's channels. TR0 is controlled separately.")
      .arg(board));
    connect(checkbox, &QCheckBox::stateChanged, this,
	    [this, board](int state) {
	      if(m_updating_trace_controls)
		return;
	      setDrsBoardChannels(board, state != Qt::Unchecked);
	      syncTraceAggregateChecks();
	      redrawSelectedSnapshot();
	    });

    auto button = new QPushButton(m_trace_board_widget);
    makeSelectionControl(button);
    button->setToolTip(
      QString("Open non-blocking DRS channel selection for board %1.")
      .arg(board));
    connect(button, &QPushButton::clicked, this,
	    [this, board]() { showDrsChannelDialog(board); });

    m_trace_board_checks.insert(board, checkbox);
    m_trace_channel_buttons.insert(board, button);
    m_trace_board_layout->addWidget(checkbox, index, 0);
    m_trace_board_layout->addWidget(button, index, 1);
  }

  QList<QString> tr0_list = tr0_labels.values();
  std::sort(tr0_list.begin(), tr0_list.end());
  m_drs_enabled_tr0_labels.clear();
  for(int index = 0; index < tr0_list.size(); ++index){
    const QString label = tr0_list[index];
    auto checkbox = new QCheckBox(label, m_trace_widget);
    makeSelectionControl(checkbox);
    checkbox->setToolTip("Draw trigger waveform " + label);
    const bool checked =
      !m_have_snapshot || !previous_tr0_labels.contains(label) ||
      previous_tr0.contains(label);
    checkbox->setChecked(checked);
    if(checked)
      m_drs_enabled_tr0_labels.insert(label);
    connect(checkbox, &QCheckBox::toggled, this,
	    [this, label](bool checked) {
	      if(m_updating_trace_controls)
		return;
	      if(checked)
		m_drs_enabled_tr0_labels.insert(label);
	      else
		m_drs_enabled_tr0_labels.remove(label);
	      syncTraceAggregateChecks();
	      redrawSelectedSnapshot();
    });
    m_trace_checks.insert(label, checkbox);
    m_trace_layout->addWidget(checkbox, index, 0);
  }
  m_trace_layout->setRowStretch(tr0_list.size(), 1);
  syncTraceAggregateChecks();
  m_updating_trace_controls = false;
}

void CalvisionMonitorTab::syncTraceAggregateChecks(){
  const bool was_updating = m_updating_trace_controls;
  m_updating_trace_controls = true;

  auto set_check_state = [](QCheckBox *checkbox, int selected, int total) {
    if(!checkbox)
      return;
    QSignalBlocker blocker(checkbox);
    if(total <= 0 || selected <= 0)
      checkbox->setCheckState(Qt::Unchecked);
    else if(selected >= total)
      checkbox->setCheckState(Qt::Checked);
    else
      checkbox->setCheckState(Qt::PartiallyChecked);
  };

  for(auto it = m_trace_board_checks.begin();
      it != m_trace_board_checks.end(); ++it){
    const int board = it.key();
    const QSet<int> available = availableDrsChannels(board);
    const QSet<int> selected_channels = m_drs_enabled_channels.value(board);
    int selected = 0;
    for(int channel: available){
      if(selected_channels.contains(channel))
	selected++;
    }
    set_check_state(it.value(), selected, available.size());

    auto button_it = m_trace_channel_buttons.find(board);
    if(button_it != m_trace_channel_buttons.end() && button_it.value()){
      button_it.value()->setText(
	QString("Channels %1/%2").arg(selected).arg(available.size()));
    }
    updateDrsChannelDialogChecks(board);
  }

  for(auto it = m_trace_checks.begin(); it != m_trace_checks.end(); ++it){
    const bool selected = m_drs_enabled_tr0_labels.contains(it.key());
    QSignalBlocker blocker(it.value());
    it.value()->setChecked(selected);
  }

  m_updating_trace_controls = was_updating;
}

QSet<int> CalvisionMonitorTab::availableDrsChannels(int board) const{
  QSet<int> channels;
  if(board < 0)
    return channels;
  for(const auto &trace: m_last_snapshot.traces){
    if(traceIsTr0(trace.label) || traceBoard(trace.label) != board)
      continue;
    const int channel = traceChannel(trace.label);
    if(channel >= 0)
      channels.insert(channel);
  }
  return channels;
}

void CalvisionMonitorTab::ensureDrsBoardChannels(int board){
  if(board < 0 || m_drs_enabled_channels.contains(board))
    return;
  m_drs_enabled_channels.insert(board, availableDrsChannels(board));
}

void CalvisionMonitorTab::setDrsBoardChannels(int board, bool enabled){
  if(board < 0)
    return;
  if(enabled)
    m_drs_enabled_channels[board] = availableDrsChannels(board);
  else
    m_drs_enabled_channels[board].clear();
  updateDrsChannelDialogChecks(board);
}

void CalvisionMonitorTab::setDrsGroupChannels(int board,
				      int group,
				      bool enabled){
  if(board < 0 || group < 0)
    return;
  ensureDrsBoardChannels(board);
  for(int channel: availableDrsChannels(board)){
    if(channel / kDrsChannels != group)
      continue;
    if(enabled)
      m_drs_enabled_channels[board].insert(channel);
    else
      m_drs_enabled_channels[board].remove(channel);
  }
  updateDrsChannelDialogChecks(board);
}

void CalvisionMonitorTab::updateDrsChannelDialogChecks(int board){
  const QSet<int> channels = m_drs_enabled_channels.value(board);
  const auto checks_it = m_trace_channel_dialog_checks.find(board);
  if(checks_it != m_trace_channel_dialog_checks.end()){
    for(auto it = checks_it.value().begin();
	it != checks_it.value().end(); ++it){
      if(!it.value())
	continue;
      QSignalBlocker blocker(it.value());
      it.value()->setChecked(channels.contains(it.key()));
    }
  }

  const auto groups_it = m_trace_channel_dialog_group_checks.find(board);
  if(groups_it == m_trace_channel_dialog_group_checks.end())
    return;
  const QSet<int> available = availableDrsChannels(board);
  for(auto it = groups_it.value().begin();
      it != groups_it.value().end(); ++it){
    if(!it.value())
      continue;
    const int group = it.key();
    int selected = 0;
    int total = 0;
    for(int channel: available){
      if(channel / kDrsChannels != group)
	continue;
      total++;
      if(channels.contains(channel))
	selected++;
    }
    QSignalBlocker blocker(it.value());
    if(total <= 0 || selected <= 0)
      it.value()->setCheckState(Qt::Unchecked);
    else if(selected >= total)
      it.value()->setCheckState(Qt::Checked);
    else
      it.value()->setCheckState(Qt::PartiallyChecked);
  }
}

void CalvisionMonitorTab::showDrsChannelDialog(int board){
  if(board < 0)
    return;
  ensureDrsBoardChannels(board);

  auto existing = m_trace_channel_dialogs.find(board);
  if(existing != m_trace_channel_dialogs.end() && existing.value()){
    updateDrsChannelDialogChecks(board);
    existing.value()->show();
    existing.value()->raise();
    existing.value()->activateWindow();
    return;
  }

  auto dialog = new QDialog(this);
  dialog->setWindowTitle(QString("DRS%1 Channel Selection").arg(board));
  dialog->setModal(false);
  auto layout = new QVBoxLayout(dialog);
  auto note = new QLabel(
    QString("Select individual DRS channels drawn for board %1. "
	    "TR0 is controlled by its own checkbox in the Monitor tab.")
    .arg(board),
    dialog);
  note->setWordWrap(true);
  layout->addWidget(note);

  QList<int> channel_list = availableDrsChannels(board).values();
  std::sort(channel_list.begin(), channel_list.end());
  QSet<int> available_groups;
  for(int channel: channel_list)
    available_groups.insert(channel / kDrsChannels);

  layout->addWidget(new QLabel("Groups", dialog));
  auto group_widget = new QWidget(dialog);
  auto group_grid = new QGridLayout(group_widget);
  group_grid->setContentsMargins(0, 0, 0, 0);
  group_grid->setHorizontalSpacing(8);
  group_grid->setVerticalSpacing(4);
  QMap<int, QCheckBox*> group_checks;
  QList<int> group_list = available_groups.values();
  std::sort(group_list.begin(), group_list.end());
  for(int index = 0; index < group_list.size(); ++index){
    const int group = group_list[index];
    auto checkbox = new QCheckBox(QString("G%1").arg(group), group_widget);
    checkbox->setTristate(true);
    makeSelectionControl(checkbox);
    checkbox->setToolTip(
      QString("Enable or disable group %1 on DRS board %2.")
	.arg(group).arg(board));
    connect(checkbox, &QCheckBox::stateChanged, this,
	    [this, board, group](int state) {
	      setDrsGroupChannels(board, group, state != Qt::Unchecked);
	      syncTraceAggregateChecks();
	      redrawSelectedSnapshot();
	    });
    group_checks.insert(group, checkbox);
    group_grid->addWidget(checkbox, index / 4, index % 4);
  }
  layout->addWidget(group_widget);

  layout->addWidget(new QLabel("Channels", dialog));
  auto grid_widget = new QWidget(dialog);
  auto grid = new QGridLayout(grid_widget);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(8);
  grid->setVerticalSpacing(4);
  QMap<int, QCheckBox*> checks;
  if(channel_list.isEmpty()){
    auto empty = new QLabel("No DRS channel traces are available yet.",
			    grid_widget);
    grid->addWidget(empty, 0, 0);
  }
  for(int index = 0; index < channel_list.size(); ++index){
    const int channel = channel_list[index];
    auto checkbox = new QCheckBox(
      QString("CH%1").arg(channel),
      grid_widget);
    makeSelectionControl(checkbox);
    checkbox->setChecked(m_drs_enabled_channels.value(board).contains(channel));
    connect(checkbox, &QCheckBox::toggled, this,
	    [this, board, channel](bool checked) {
	      if(checked)
		m_drs_enabled_channels[board].insert(channel);
	      else
		m_drs_enabled_channels[board].remove(channel);
	      syncTraceAggregateChecks();
	      redrawSelectedSnapshot();
	    });
    checks.insert(channel, checkbox);
    grid->addWidget(checkbox, index / kDrsChannels, index % kDrsChannels);
  }
  layout->addWidget(grid_widget);

  auto buttons = new QHBoxLayout();
  auto all = new QPushButton("All", dialog);
  auto none = new QPushButton("None", dialog);
  auto close = new QPushButton("Close", dialog);
  makeSelectionControl(all);
  makeSelectionControl(none);
  makeSelectionControl(close);
  buttons->addWidget(all);
  buttons->addWidget(none);
  buttons->addStretch(1);
  buttons->addWidget(close);
  layout->addLayout(buttons);

  connect(all, &QPushButton::clicked, this, [this, board]() {
    setDrsBoardChannels(board, true);
    syncTraceAggregateChecks();
    redrawSelectedSnapshot();
  });
  connect(none, &QPushButton::clicked, this, [this, board]() {
    setDrsBoardChannels(board, false);
    syncTraceAggregateChecks();
    redrawSelectedSnapshot();
  });
  connect(close, &QPushButton::clicked, dialog, &QDialog::hide);

  m_trace_channel_dialogs.insert(board, dialog);
  m_trace_channel_dialog_checks.insert(board, checks);
  m_trace_channel_dialog_group_checks.insert(board, group_checks);
  updateDrsChannelDialogChecks(board);
  dialog->resize(520, 260);
  dialog->show();
  dialog->raise();
  dialog->activateWindow();
}

void CalvisionMonitorTab::redrawSelectedSnapshot(){
  if(!m_have_snapshot){
    m_plot->setSnapshot(CalvisionMonitorSnapshot());
    return;
  }

  CalvisionMonitorSnapshot selected = m_last_snapshot;
  selected.traces.clear();
  for(const auto &trace: m_last_snapshot.traces){
    if(traceIsTr0(trace.label)){
      if(m_drs_enabled_tr0_labels.contains(trace.label))
	selected.traces.push_back(trace);
      continue;
    }
    const int board = traceBoard(trace.label);
    const int channel = traceChannel(trace.label);
    if(board >= 0 && channel >= 0 &&
       m_drs_enabled_channels.value(board).contains(channel))
      selected.traces.push_back(trace);
  }
  m_status_label->setText(m_last_snapshot.status);
  m_plot->setSnapshot(selected);
}

void CalvisionMonitorTab::ensureFersBoardChannels(int board){
  if(board < 0)
    return;
  if(m_fers_enabled_channels.contains(board))
    return;
  QSet<int> channels;
  for(int channel = 0; channel < kFersChannels; ++channel)
    channels.insert(channel);
  m_fers_enabled_channels.insert(board, channels);
}

void CalvisionMonitorTab::setFersBoardChannels(int board, bool enabled){
  if(board < 0)
    return;
  if(enabled){
    QSet<int> channels;
    for(int channel = 0; channel < kFersChannels; ++channel)
      channels.insert(channel);
    m_fers_enabled_channels[board] = channels;
  }else{
    m_fers_enabled_channels[board].clear();
  }
  updateFersChannelDialogChecks(board);
}

void CalvisionMonitorTab::syncFersControls(){
  const bool was_updating = m_updating_fers_controls;
  m_updating_fers_controls = true;

  int selected_total = 0;
  const int total =
    m_fers_board_checks.size() * kFersChannels;
  for(auto it = m_fers_board_checks.begin();
      it != m_fers_board_checks.end(); ++it){
    const int board = it.key();
    const int selected = m_fers_enabled_channels.value(board).size();
    selected_total += selected;
    {
      QSignalBlocker blocker(it.value());
      if(selected <= 0)
	it.value()->setCheckState(Qt::Unchecked);
      else if(selected >= kFersChannels)
	it.value()->setCheckState(Qt::Checked);
      else
	it.value()->setCheckState(Qt::PartiallyChecked);
    }
    auto button_it = m_fers_channel_buttons.find(board);
    if(button_it != m_fers_channel_buttons.end() && button_it.value()){
      button_it.value()->setText(
	QString("Channels %1/%2").arg(selected).arg(kFersChannels));
    }
  }

  {
    QSignalBlocker blocker(m_fers_all_check);
    if(total <= 0 || selected_total <= 0)
      m_fers_all_check->setCheckState(Qt::Unchecked);
    else if(selected_total >= total)
      m_fers_all_check->setCheckState(Qt::Checked);
    else
      m_fers_all_check->setCheckState(Qt::PartiallyChecked);
  }

  m_updating_fers_controls = was_updating;
}

void CalvisionMonitorTab::updateFersChannelDialogChecks(int board){
  const auto checks_it = m_fers_channel_dialog_checks.find(board);
  if(checks_it == m_fers_channel_dialog_checks.end())
    return;
  const QSet<int> channels = m_fers_enabled_channels.value(board);
  for(auto it = checks_it.value().begin(); it != checks_it.value().end(); ++it){
    if(!it.value())
      continue;
    QSignalBlocker blocker(it.value());
    it.value()->setChecked(channels.contains(it.key()));
  }
}

void CalvisionMonitorTab::showFersChannelDialog(int board){
  if(board < 0)
    return;
  ensureFersBoardChannels(board);

  auto existing = m_fers_channel_dialogs.find(board);
  if(existing != m_fers_channel_dialogs.end() && existing.value()){
    updateFersChannelDialogChecks(board);
    existing.value()->show();
    existing.value()->raise();
    existing.value()->activateWindow();
    return;
  }

  auto dialog = new QDialog(this);
  dialog->setWindowTitle(QString("FERS%1 Channel Selection").arg(board));
  dialog->setModal(false);
  auto layout = new QVBoxLayout(dialog);
  auto note = new QLabel(
    QString("Select individual channels drawn for FERS board %1. "
	    "The board checkbox in the Monitor tab selects all 64 channels.")
    .arg(board),
    dialog);
  note->setWordWrap(true);
  layout->addWidget(note);

  auto grid_widget = new QWidget(dialog);
  auto grid = new QGridLayout(grid_widget);
  grid->setHorizontalSpacing(8);
  grid->setVerticalSpacing(4);
  QMap<int, QCheckBox*> checks;
  for(int channel = 0; channel < kFersChannels; ++channel){
    auto checkbox = new QCheckBox(QString("Ch %1").arg(channel), grid_widget);
    makeSelectionControl(checkbox);
    checkbox->setChecked(m_fers_enabled_channels.value(board).contains(channel));
    connect(checkbox, &QCheckBox::toggled, this,
	    [this, board, channel](bool checked) {
	      if(checked)
		m_fers_enabled_channels[board].insert(channel);
	      else
		m_fers_enabled_channels[board].remove(channel);
	      syncFersControls();
	      redrawFersHistograms();
	    });
    checks.insert(channel, checkbox);
    grid->addWidget(checkbox, channel / 8, channel % 8);
  }
  layout->addWidget(grid_widget);

  auto buttons = new QHBoxLayout();
  auto all = new QPushButton("All", dialog);
  auto none = new QPushButton("None", dialog);
  auto close = new QPushButton("Close", dialog);
  makeSelectionControl(all);
  makeSelectionControl(none);
  makeSelectionControl(close);
  buttons->addWidget(all);
  buttons->addWidget(none);
  buttons->addStretch(1);
  buttons->addWidget(close);
  layout->addLayout(buttons);

  connect(all, &QPushButton::clicked, this, [this, board]() {
    setFersBoardChannels(board, true);
    syncFersControls();
    redrawFersHistograms();
  });
  connect(none, &QPushButton::clicked, this, [this, board]() {
    setFersBoardChannels(board, false);
    syncFersControls();
    redrawFersHistograms();
  });
  connect(close, &QPushButton::clicked, dialog, &QDialog::hide);

  m_fers_channel_dialogs.insert(board, dialog);
  m_fers_channel_dialog_checks.insert(board, checks);
  dialog->resize(560, 360);
  dialog->show();
  dialog->raise();
  dialog->activateWindow();
}

void CalvisionMonitorTab::updateFersControls(const QVector<int> &snapshot_boards){
  QSet<int> boards;
  for(int board: snapshot_boards)
    if(board >= 0)
      boards.insert(board);

  bool rebuild = boards.size() != m_fers_board_checks.size();
  if(!rebuild){
    for(int board: boards){
      if(!m_fers_board_checks.contains(board)){
	rebuild = true;
	break;
      }
    }
  }
  if(!rebuild)
    return;

  m_updating_fers_controls = true;
  QMap<int, QSet<int> > previous_channels = m_fers_enabled_channels;
  for(auto it = m_fers_board_checks.constBegin();
      it != m_fers_board_checks.constEnd(); ++it){
    if(!previous_channels.contains(it.key())){
      previous_channels.insert(it.key(), QSet<int>());
      if(it.value()->checkState() != Qt::Unchecked){
	for(int channel = 0; channel < kFersChannels; ++channel)
	  previous_channels[it.key()].insert(channel);
      }
    }
  }

  for(auto it = m_fers_channel_dialogs.begin();
      it != m_fers_channel_dialogs.end();){
    if(boards.contains(it.key())){
      ++it;
      continue;
    }
    if(it.value()){
      it.value()->hide();
      it.value()->deleteLater();
    }
    m_fers_channel_dialog_checks.remove(it.key());
    it = m_fers_channel_dialogs.erase(it);
  }

  clearLayoutWidgets(m_fers_board_layout, m_fers_board_widget);
  m_fers_board_checks.clear();
  m_fers_channel_buttons.clear();
  m_fers_enabled_channels.clear();

  QList<int> board_list = boards.values();
  std::sort(board_list.begin(), board_list.end());
  for(int index = 0; index < board_list.size(); ++index){
    const int board = board_list[index];
    if(previous_channels.contains(board))
      m_fers_enabled_channels.insert(board, previous_channels.value(board));
    ensureFersBoardChannels(board);

    auto checkbox = new QCheckBox(QString("FERS%1").arg(board),
				  m_fers_board_widget);
    makeSelectionControl(checkbox);
    checkbox->setTristate(true);
    checkbox->setToolTip(
      QString("Check to draw all channels from FERS board %1; "
	      "uncheck to hide the board.")
      .arg(board));
    connect(checkbox, &QCheckBox::stateChanged, this,
	    [this, board](int state) {
	      if(m_updating_fers_controls)
		return;
	      setFersBoardChannels(board, state != Qt::Unchecked);
	      syncFersControls();
	      redrawFersHistograms();
    });

    auto button = new QPushButton(m_fers_board_widget);
    makeSelectionControl(button);
    button->setToolTip(
      QString("Open non-blocking channel selection for FERS board %1.")
      .arg(board));
    connect(button, &QPushButton::clicked, this,
	    [this, board]() { showFersChannelDialog(board); });

    m_fers_board_checks.insert(board, checkbox);
    m_fers_channel_buttons.insert(board, button);
    const int row = index / 2;
    const int column = (index % 2) * 2;
    m_fers_board_layout->addWidget(checkbox, row, column);
    m_fers_board_layout->addWidget(button, row, column + 1);
  }
  m_updating_fers_controls = false;
  syncFersControls();
}

void CalvisionMonitorTab::redrawFersHistograms(){
  auto selected_histograms = [this](FersHistKind kind) {
    QVector<CalvisionMonitorTrace> traces;
    for(auto board_it = m_fers_board_checks.constBegin();
	board_it != m_fers_board_checks.constEnd(); ++board_it){
      const int board = board_it.key();
      const QSet<int> channels = m_fers_enabled_channels.value(board);
      if(channels.isEmpty())
	continue;
      QList<int> channel_list = channels.values();
      std::sort(channel_list.begin(), channel_list.end());
      for(int channel: channel_list){
	if(channel < 0 || channel >= kFersChannels)
	  continue;
	const QString key = fersHistKey(board, channel);
	auto hist_it = g_fers_histograms[kind].constFind(key);
	if(hist_it == g_fers_histograms[kind].constEnd())
	  continue;
	bool have_counts = false;
	CalvisionMonitorTrace trace;
	trace.label = key;
	trace.samples.reserve(hist_it.value().size());
	for(uint32_t count: hist_it.value()){
	  if(count > 0)
	    have_counts = true;
	  trace.samples.push_back(static_cast<float>(count));
	}
	if(have_counts)
	  traces.push_back(std::move(trace));
      }
    }
    return traces;
  };

  QVector<CalvisionMonitorTrace> hg = selected_histograms(kFersHistHg);
  QVector<CalvisionMonitorTrace> lg = selected_histograms(kFersHistLg);
  QVector<CalvisionMonitorTrace> toa = selected_histograms(kFersHistToa);
  QVector<CalvisionMonitorTrace> tot = selected_histograms(kFersHistTot);

  m_fers_hg_plot->setHistograms(hg, kFersHistBins, "FERS HG Histogram");
  m_fers_lg_plot->setHistograms(lg, kFersHistBins, "FERS LG Histogram");
  m_fers_toa_plot->setHistograms(toa, kFersHistBins, "FERS TOA Histogram");
  m_fers_tot_plot->setHistograms(tot, kFersTotHistBins, "FERS TOT Histogram");

  syncFersControls();

  m_fers_status_label->setText(
    QString("%1 | selected histograms HG/LG/TOA/TOT = %2/%3/%4/%5")
    .arg(m_have_fers_histogram
	 ? m_last_fers_histogram.status
	 : QString("Waiting for FERS histogram snapshot"))
    .arg(hg.size())
    .arg(lg.size())
    .arg(toa.size())
    .arg(tot.size()));
}

void CalvisionMonitorTab::resetFersHistograms(){
  for(int kind = 0; kind < kFersHistKinds; ++kind)
    g_fers_histograms[kind].clear();
  m_have_fers_histogram = false;
  redrawFersHistograms();
}
