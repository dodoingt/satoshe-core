#include "faucetpage.h"

#include "chainparams.h"
#include "chainparamsbase.h"
#include "random.h"
#include "util.h"
#include "utilstrencodings.h"
#include "wallet/faucet.h"
#include "walletmodel.h"

#include <QDateTime>
#include <QApplication>
#include <QClipboard>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QHostAddress>

FaucetPage::FaucetPage(QWidget *parent) :
    QWidget(parent),
    network(new QNetworkAccessManager(this)),
    walletModel(0)
{
    QVBoxLayout *layout = new QVBoxLayout(this);
    QFormLayout *connection = new QFormLayout();

    const QString defaultEndpoint = QString("http://127.0.0.1:%1")
        .arg(BaseParams().RPCPort());
    endpointEdit = new QLineEdit(QString::fromStdString(GetArg("-fauceturl", defaultEndpoint.toStdString())), this);
    userEdit = new QLineEdit(this);
    passwordEdit = new QLineEdit(this);
    passwordEdit->setEchoMode(QLineEdit::Password);
    addressEdit = new QLineEdit(this);
    donationAddressEdit = new QLineEdit(QString::fromStdString(GetArg("-faucetdonationaddress", "")), this);
    donationLabelEdit = new QLineEdit(tr("Satoshe Faucet donation"), this);
    connection->addRow(tr("Faucet RPC endpoint"), endpointEdit);
    connection->addRow(tr("RPC user"), userEdit);
    connection->addRow(tr("RPC password"), passwordEdit);
    connection->addRow(tr("Your receiving address"), addressEdit);
    layout->addLayout(connection);

    QFormLayout *status = new QFormLayout();
    availableLabel = new QLabel(tr("Unknown"), this);
    lastClaimLabel = new QLabel(tr("Unknown"), this);
    nextClaimLabel = new QLabel(tr("Unknown"), this);
    balanceLabel = new QLabel(tr("Unknown"), this);
    status->addRow(tr("Available to claim"), availableLabel);
    status->addRow(tr("Previous claim"), lastClaimLabel);
    status->addRow(tr("Next accrual"), nextClaimLabel);
    status->addRow(tr("Faucet balance"), balanceLabel);
    layout->addLayout(status);

    QHBoxLayout *claimControls = new QHBoxLayout();
    QPushButton *refreshButton = new QPushButton(tr("Refresh"), this);
    claimButton = new QPushButton(tr("Claim"), this);
    claimControls->addWidget(refreshButton);
    claimControls->addWidget(claimButton);
    claimControls->addStretch();
    layout->addLayout(claimControls);

    QFormLayout *donation = new QFormLayout();
    donation->addRow(tr("Faucet donation address"), donationAddressEdit);
    donation->addRow(tr("Label"), donationLabelEdit);
    QHBoxLayout *donationButtons = new QHBoxLayout();
    QPushButton *copyButton = new QPushButton(tr("Copy address"), this);
    QPushButton *donateButton = new QPushButton(tr("Donate to Faucet"), this);
    donationButtons->addWidget(copyButton);
    donationButtons->addWidget(donateButton);
    donation->addRow(donationButtons);
    layout->addLayout(donation);

    statusLabel = new QLabel(tr("Enter a wallet address you control, then refresh Faucet status."), this);
    statusLabel->setWordWrap(true);
    layout->addWidget(statusLabel);
    layout->addStretch();

    connect(refreshButton, &QPushButton::clicked, this, &FaucetPage::refresh);
    connect(claimButton, &QPushButton::clicked, this, &FaucetPage::claim);
    connect(donateButton, &QPushButton::clicked, this, &FaucetPage::donate);
    connect(copyButton, &QPushButton::clicked, this, [this]() {
        QApplication::clipboard()->setText(donationAddressEdit->text());
        statusLabel->setText(tr("Faucet donation address copied."));
    });
}

void FaucetPage::setWalletModel(WalletModel *model)
{
    walletModel = model;
}

bool FaucetPage::postRPC(const QString& method, const QJsonArray& params)
{
    const QUrl endpoint(endpointEdit->text().trimmed());
    const QString host = endpoint.host().toLower();
    QHostAddress parsedHost;
    const bool loopback = host == "localhost" || (parsedHost.setAddress(host) && parsedHost.isLoopback());
    if (!endpoint.isValid() || endpoint.scheme().isEmpty() ||
        (endpoint.scheme().toLower() != "https" && !(endpoint.scheme().toLower() == "http" && loopback))) {
        statusLabel->setText(tr("Use HTTPS for remote Faucet servers. Plain HTTP is allowed only for localhost."));
        return false;
    }

    QJsonObject requestObject;
    requestObject.insert("jsonrpc", "1.0");
    requestObject.insert("id", "faucet");
    requestObject.insert("method", method);
    requestObject.insert("params", params);
    QNetworkRequest request(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const QByteArray credentials = (userEdit->text() + ":" + passwordEdit->text()).toUtf8().toBase64();
    request.setRawHeader("Authorization", "Basic " + credentials);
    QNetworkReply *reply = network->post(request, QJsonDocument(requestObject).toJson(QJsonDocument::Compact));
    claimButton->setEnabled(false);
    connect(reply, &QNetworkReply::finished, this, [this, reply, method]() {
        claimButton->setEnabled(true);
        const QByteArray body = reply->readAll();
        const QNetworkReply::NetworkError networkError = reply->error();
        const QString networkErrorText = reply->errorString();
        reply->deleteLater();
        if (networkError != QNetworkReply::NoError) {
            statusLabel->setText(tr("Faucet request failed: %1").arg(networkErrorText));
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            statusLabel->setText(tr("Faucet returned an invalid response."));
            return;
        }
        const QJsonObject response = document.object();
        const QJsonValue rpcError = response.value("error");
        if (!rpcError.isNull() && rpcError.isObject()) {
            const QString message = rpcError.toObject().value("message").toString();
            statusLabel->setText(message.isEmpty() ? tr("Faucet rejected the request.") : message);
            return;
        }
        const QJsonValue resultValue = response.value("result");
        if (!resultValue.isObject()) {
            statusLabel->setText(tr("Faucet returned an invalid result."));
            return;
        }
        const QJsonObject result = resultValue.toObject();
        if (method == "faucetinfo") {
            availableLabel->setText(result.value("available").toString());
            balanceLabel->setText(result.value("balance").toString());
            const qint64 lastClaim = result.value("last_claim").toVariant().toLongLong();
            lastClaimLabel->setText(lastClaim > 0
                ? QDateTime::fromSecsSinceEpoch(lastClaim).toLocalTime().toString()
                : tr("No previous claim"));
            const qint64 nextIn = result.value("next_in").toVariant().toLongLong();
            nextClaimLabel->setText(nextIn > 0 ? tr("%1 seconds").arg(nextIn) : tr("Available now"));
            const QString donationAddress = result.value("donation_address").toString();
            if (!donationAddress.isEmpty())
                donationAddressEdit->setText(donationAddress);
            statusLabel->setText(tr("Faucet status updated."));
        } else {
            statusLabel->setText(tr("Claim %1 SATO sent in transaction %2")
                .arg(result.value("amount").toString(), result.value("txid").toString()));
            refresh();
        }
    });
    return true;
}

void FaucetPage::refresh()
{
    if (!walletModel || !walletModel->validateAddress(addressEdit->text())) {
        statusLabel->setText(tr("Enter a valid receiving address controlled by this wallet."));
        return;
    }
    QJsonArray params;
    params.append(addressEdit->text());
    postRPC("faucetinfo", params);
}

void FaucetPage::claim()
{
    if (!Faucet::IsNetworkSupported() || !walletModel) {
        statusLabel->setText(tr("Faucet claims are unavailable on this network."));
        return;
    }
    const QString address = addressEdit->text().trimmed();
    if (!walletModel->validateAddress(address)) {
        statusLabel->setText(tr("Enter a valid receiving address controlled by this wallet."));
        return;
    }
    const std::string networkName = Params().NetworkIDString();
    const std::string nonce = GetRandHash().GetHex();
    const int64_t requestTime = GetTime();
    const uint256 claimHash = Faucet::ClaimHash(networkName, address.toStdString(), nonce, requestTime);
    std::vector<unsigned char> signature;
    if (!walletModel->signFaucetClaim(address, claimHash, signature)) {
        statusLabel->setText(tr("The wallet could not sign this claim. Unlock the wallet and use an address with its private key."));
        return;
    }

    QJsonArray params;
    params.append(QString::fromStdString(networkName));
    params.append(address);
    params.append(QString::fromStdString(nonce));
    params.append((double)requestTime);
    params.append(QString::fromStdString(EncodeBase64(&signature[0], signature.size())));
    postRPC("faucetclaim", params);
}

void FaucetPage::donate()
{
    const QString address = donationAddressEdit->text().trimmed();
    if (!walletModel || !walletModel->validateAddress(address)) {
        statusLabel->setText(tr("The Faucet donation address is invalid."));
        return;
    }
    Q_EMIT donationRequested(address, donationLabelEdit->text());
}
