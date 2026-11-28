#pragma once

// Declarative UI contributed by extension results: the strict schema Zinc validates before it
// draws anything. Extension code only ever returns DATA; Zinc renders it with its own components,
// as plain text. No function here does I/O or touches Qt GUI, so the helper results, the controller
// and the tests share them.
//
// Element objects (every one: "type" plus the listed fields, nothing else):
//   dialog body : text {text}, input {id,label,default?,multiline?}, choice {id,label,options,default?},
//                 checkbox {id,label,default?}
//   panel body  : heading {text}, text {text}, list {items}, table {columns,rows}, code {text},
//                 button {label,command}
// Result objects:
//   showDialog  {kind,title,elements,buttons:[{id,label}]}   (1..kMaxDialogButtons buttons)
//   updatePanel {kind,panel,content}
//   setStatus   {kind,item,text}
// Limits are in ExtensionProtocol.hpp (limits::kMax*Ui*). A violation yields an error message
// (never a partial result).

#include "core/result.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

namespace zinc::extensions {

// nullopt when valid, else why not.
std::optional<QString> validateShowDialog(const QJsonObject& result);
std::optional<QString> validateUpdatePanel(const QJsonObject& result);
std::optional<QString> validateSetStatus(const QJsonObject& result);

// The command IDs of the buttons in an updatePanel result's content.
QStringList panelButtonCommands(const QJsonObject& updatePanel);

// The {button, values} object a command receives when the user submits `dialog` (a validated
// showDialog result) with `buttonId`. `values` maps element IDs to what the user entered; it is
// checked against what the dialog showed: only declared inputs are kept, a choice must be one of
// its options, a checkbox a bool, text at most kMaxUiTextBytes. Missing values take the element's
// default (first option, unchecked, empty text).
zinc::Result<QJsonObject, QString> buildDialogInput(const QJsonObject& dialog, const QString& buttonId,
                                                    const QJsonObject& values);

// Serialized (compact JSON) size of `object`, for the total-size limit.
qsizetype serializedSize(const QJsonObject& object);

}  // namespace zinc::extensions
