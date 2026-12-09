#ifndef SATOSHE_QT_FAUCETPAGE_H
#define SATOSHE_QT_FAUCETPAGE_H

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QJsonArray;
class QNetworkAccessManager;
class WalletModel;

class FaucetPage : public QWidget
{
    Q_OBJECT

public:
    explicit FaucetPage(QWidget *parent = 0);
    void setWalletModel(WalletModel *model);

Q_SIGNALS:
    void donationRequested(const QString& address, const QString& label);

private Q_SLOTS:
    void refresh();
    void claim();
    void donate();

private:
    QNetworkAccessManager *network;
    WalletModel *walletModel;
    QLineEdit *endpointEdit;
    QLineEdit *userEdit;
    QLineEdit *passwordEdit;
    QLineEdit *addressEdit;
    QLineEdit *donationAddressEdit;
    QLineEdit *donationLabelEdit;
    QLabel *availableLabel;
    QLabel *lastClaimLabel;
    QLabel *nextClaimLabel;
    QLabel *balanceLabel;
    QLabel *statusLabel;
    QPushButton *claimButton;

    bool postRPC(const QString& method, const QJsonArray& params);
};

#endif
