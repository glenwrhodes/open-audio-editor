#pragma once

#include "AudioBuffer.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

// Registry of the destructive effects in the Effects menu. Each effect describes its parameters,
// so the UI can build its dialog without effect-specific code.
namespace Effects {

struct Param
{
    enum class Kind { Number, Choice, Toggle };
    QString key;
    QString label;
    Kind kind = Kind::Number;
    double min = 0, max = 1, def = 0, step = 1;
    int decimals = 0;
    QString suffix;
    QStringList choices; // Choice: value is the index
};

using Values = QHash<QString, double>;
using Apply = std::function<bool(AudioBuffer &buffer, const Values &values, QString *error)>;

struct Effect
{
    QString id;
    QString name;
    QString group;
    QString description;
    QList<Param> params;
    Apply apply;
    bool usesFFmpeg = false;
    bool changesLength = false;

    Values defaults() const;
};

const QList<Effect> &all();
const Effect *find(const QString &id);
QStringList groups();

// Runs an effect by id with the given values (missing values use defaults).
bool run(const QString &id, AudioBuffer &buffer, const Values &values = {}, QString *error = nullptr);

} // namespace Effects
