#pragma once

#include <QDialog>
#include <QStringList>

class QButtonGroup;
class QLabel;
class QPushButton;
class QVBoxLayout;

namespace ada {

class PiSetupDialog : public QDialog {
    Q_OBJECT
public:
    explicit PiSetupDialog(const QStringList &candidates,
                           const QString &initialError = QString(),
                           QWidget *parent = nullptr);

    QString selectedCommand() const { return m_selectedCommand; }

public slots:
    void accept() override;

private slots:
    void chooseCustom();

private:
    void addCandidate(const QString &path, bool select);
    QString currentSelection() const;
    void setError(const QString &text);

    QWidget *m_candidateGroup = nullptr;
    QVBoxLayout *m_candidateLayout = nullptr;
    QButtonGroup *m_group = nullptr;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_browseButton = nullptr;
    QPushButton *m_confirmButton = nullptr;
    QPushButton *m_quitButton = nullptr;
    QStringList m_paths;
    QString m_selectedCommand;
};

} // namespace ada
