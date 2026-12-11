#include "mainwindow.h"

#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHeaderView>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QTableView>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>
#include <QDesktopServices>
#include <QUrl>

#include "archive_utils.h"

// ============================================================
// 构造 / 析构
// ============================================================
MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    createActions();
    createMenus();
    createToolBars();
    createCentralWidget();
    createStatusBar();

    createConnections();
    updateActionEnableState();

    setWindowTitle(tr("小小小压缩工具_igp"));
    resize(960, 620);

    QString qss = R"(
QTableView {
    border: 0px solid #d0d5dd;
    border-radius: 0px;
    padding: 0px 0px;
}
QTableView::viewport {
    border-radius: 0px;
}
QToolBar {
    border: none;
    padding: 4px;
    spacing: 4px;
}
)";
    this->setStyleSheet(qss);
}

MainWindow::~MainWindow() = default;

// ============================================================
// createActions
// ============================================================
void MainWindow::createActions()
{
    actOpen       = new QAction(tr("打开(&O)..."), this);
    actNewArchive = new QAction(tr("新建压缩包(&N)..."), this);
    actExtract    = new QAction(tr("提取(&X)..."), this);
    actTest       = new QAction(tr("测试(&T)"), this);
    actExit       = new QAction(tr("退出(&Q)"), this);

    actUp         = new QAction(tr("向上(&U)"), this);
    actRefresh    = new QAction(tr("刷新(&R)"), this);
    actBack       = new QAction(tr("后退(&B)"), this);
    actForward    = new QAction(tr("前进(&F)"), this);
    actBack->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    actForward->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Right));

    actSelectAll  = new QAction(tr("全选(&A)"), this);
    actInvertSel  = new QAction(tr("反向选择(&I)"), this);
    actCopy       = new QAction(tr("复制(&C)"), this);

    actOptions    = new QAction(tr("选项(&O)..."), this);
    actAbout      = new QAction(tr("关于 7-Zip(&A)..."), this);
}

// ============================================================
// createMenus
// ============================================================
void MainWindow::createMenus()
{
    QMenuBar *bar = menuBar();

    menuFile = bar->addMenu(tr("文件(&F)"));
    menuFile->addAction(actOpen);
    menuFile->addAction(actNewArchive);
    menuFile->addSeparator();
    menuFile->addAction(actExtract);
    menuFile->addAction(actTest);
    menuFile->addSeparator();
    menuFile->addAction(actExit);

    menuEdit = bar->addMenu(tr("编辑(&E)"));
    menuEdit->addAction(actSelectAll);
    menuEdit->addAction(actInvertSel);
    menuEdit->addSeparator();
    menuEdit->addAction(actCopy);

    menuView = bar->addMenu(tr("查看(&V)"));
    menuView->addAction(actBack);
    menuView->addAction(actForward);
    menuView->addSeparator();
    menuView->addAction(actUp);
    menuView->addAction(actRefresh);

    menuTools = bar->addMenu(tr("工具(&T)"));
    menuTools->addAction(actOptions);

    menuHelp = bar->addMenu(tr("帮助(&H)"));
    menuHelp->addAction(actAbout);
}

// ============================================================
// createToolBars
// ============================================================
void MainWindow::createToolBars()
{
    mainToolBar = addToolBar(tr("主工具栏"));
    mainToolBar->setMovable(false);
    mainToolBar->setToolButtonStyle(Qt::ToolButtonTextOnly);

    mainToolBar->addAction(actBack);
    mainToolBar->addAction(actForward);
    mainToolBar->addAction(actUp);
    mainToolBar->addSeparator();

    mainToolBar->addAction(actOpen);
    mainToolBar->addAction(actNewArchive);
    mainToolBar->addAction(actExtract);
    mainToolBar->addAction(actTest);

    mainToolBar->addSeparator();
    mainToolBar->addAction(actRefresh);
}

// ============================================================
// createCentralWidget
// ============================================================
void MainWindow::createCentralWidget()
{
    QWidget *central = new QWidget(this);
    setCentralWidget(central);

    QVBoxLayout *vLayout = new QVBoxLayout(central);
    vLayout->setContentsMargins(4, 4, 4, 4);
    vLayout->setSpacing(4);

    addressEdit = new QLineEdit(central);
    addressEdit->setPlaceholderText(tr("当前路径"));
    addressEdit->setClearButtonEnabled(true);
    vLayout->addWidget(addressEdit);

    fileListView = new QTableView(central);

    fileSystemModel = new QFileSystemModel(this);
    fileSystemModel->setReadOnly(true);
    fileSystemModel->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot);
    fileSystemModel->setRootPath(QString());

    fileListView->setModel(fileSystemModel);

    fileListView->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileListView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    fileListView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fileListView->verticalHeader()->setVisible(false);
    fileListView->horizontalHeader()->setStretchLastSection(true);

    vLayout->addWidget(fileListView, 1);
}

// ============================================================
// 状态栏
// statusBar() 也是 QMainWindow 自带，不要 new QStatusBar！
// 阶段 4：选中信息和磁盘信息都用 addPermanentWidget 放永久区，
//         永久区不受 showMessage 影响，两者常驻可见；
//         操作消息（压缩/提取/测试）仍走 showMessage，显示在左侧临时区。
// ============================================================
void MainWindow::createStatusBar()
{
    // ---- 永久区：先加的在左，后加的在右 ----
    selectionLabel = new QLabel(tr("0 个对象"), statusBar());
    statusBar()->addPermanentWidget(selectionLabel, 0);

    diskLabel = new QLabel(tr("可用空间 --"), statusBar());
    statusBar()->addPermanentWidget(diskLabel, 0);

    // ---- 临时消息区：3 秒后自动消失；之后左侧空白，
    //      操作时（压缩/提取/测试）结果在这里显示 8 秒 ----
    statusBar()->showMessage(tr("就绪"), 3000);
}

// ============================================================
// createConnections
// ============================================================
void MainWindow::createConnections()
{
    connect(actUp,      &QAction::triggered, this, &MainWindow::navGoUp);
    connect(actBack,    &QAction::triggered, this, &MainWindow::navGoBack);
    connect(actForward, &QAction::triggered, this, &MainWindow::navGoForward);
    connect(actRefresh, &QAction::triggered, this, &MainWindow::onRefresh);

    connect(fileListView, &QTableView::doubleClicked,
            this, &MainWindow::onFileDoubleClicked);

    connect(addressEdit, &QLineEdit::returnPressed,
            this, &MainWindow::onAddressReturnPressed);

    connect(fileListView->selectionModel(),
            &QItemSelectionModel::selectionChanged,
            this, &MainWindow::onSelectionChanged);

    connect(actSelectAll, &QAction::triggered, this, &MainWindow::onSelectAll);
    connect(actInvertSel, &QAction::triggered, this, &MainWindow::onInvertSelection);
    connect(actCopy,      &QAction::triggered, this, &MainWindow::onCopy);
    connect(actOpen,      &QAction::triggered, this, &MainWindow::onOpen);

    // ---- 阶段 4 ----
    connect(actNewArchive, &QAction::triggered, this, &MainWindow::onAddArchive);
    connect(actExtract,    &QAction::triggered, this, &MainWindow::onExtract);
    connect(actTest,       &QAction::triggered, this, &MainWindow::onTest);
}

// ============================================================
// changeDirectory
// ============================================================
void MainWindow::changeDirectory(const QString &newPath, bool recordHistory)
{
    if (newPath.trimmed().isEmpty()) return;

    QFileInfo info(newPath);
    if (!info.exists() || !info.isDir()) return;

    const QString cleanPath = QDir::cleanPath(info.absoluteFilePath());

    fileSystemModel->setRootPath(cleanPath);
    const QModelIndex rootIndex = fileSystemModel->index(cleanPath);
    if (!rootIndex.isValid()) return;
    fileListView->setRootIndex(rootIndex);

    m_currentPath = cleanPath;
    addressEdit->setText(cleanPath);

    if (recordHistory) {
        const bool sameAsCurrent =
            m_navIndex >= 0
            && m_navIndex < m_navHistory.size()
            && m_navHistory.at(m_navIndex) == cleanPath;

        if (!sameAsCurrent) {
            while (m_navHistory.size() > m_navIndex + 1) {
                m_navHistory.removeLast();
            }
            m_navHistory.append(cleanPath);
            m_navIndex = m_navHistory.size() - 1;
        }
    }

    updateActionEnableState();
}

// ============================================================
// updateActionEnableState
// ============================================================
void MainWindow::updateActionEnableState()
{
    if (actBack) {
        actBack->setEnabled(m_navIndex > 0);
    }
    if (actForward) {
        actForward->setEnabled(m_navIndex >= 0
                               && m_navIndex < m_navHistory.size() - 1);
    }
    if (actUp) {
        if (m_currentPath.isEmpty()) {
            actUp->setEnabled(false);
        } else {
            QDir dir(m_currentPath);
            actUp->setEnabled(dir.cdUp());
        }
    }
    if (actRefresh) {
        actRefresh->setEnabled(!m_currentPath.isEmpty());
    }

    // ---- 选中相关 ----
    QItemSelectionModel *sel = fileListView ? fileListView->selectionModel() : nullptr;
    const QModelIndexList rows = sel ? sel->selectedRows() : QModelIndexList();
    const int selCount = rows.size();

    bool hasContent = false;
    if (fileListView && fileSystemModel) {
        hasContent = fileSystemModel->rowCount(fileListView->rootIndex()) > 0;
    }

    // 单个 .zip 才允许提取/测试（阶段 4 用后缀粗筛）
    bool singleZip = false;
    if (selCount == 1 && fileSystemModel) {
        const QModelIndex idx = rows.first();
        singleZip = !fileSystemModel->isDir(idx)
                    && fileSystemModel->filePath(idx)
                           .endsWith(".zip", Qt::CaseInsensitive);
    }

    if (actSelectAll)  actSelectAll->setEnabled(hasContent);
    if (actInvertSel)  actInvertSel->setEnabled(hasContent);
    if (actCopy)       actCopy->setEnabled(selCount > 0);
    if (actNewArchive) actNewArchive->setEnabled(selCount > 0);
    if (actExtract)    actExtract->setEnabled(singleZip);
    if (actTest)       actTest->setEnabled(singleZip);
    if (actOpen)       actOpen->setEnabled(selCount == 1);
}

// ============================================================
// 导航
// ============================================================
void MainWindow::navGoUp()
{
    if (m_currentPath.isEmpty()) return;
    QDir dir(m_currentPath);
    if (dir.cdUp()) {
        changeDirectory(dir.absolutePath());
    }
}

void MainWindow::onFileDoubleClicked(const QModelIndex &index)
{
    openIndex(index);
}

void MainWindow::onAddressReturnPressed()
{
    const QString path = addressEdit->text().trimmed();
    if (path.isEmpty()) return;
    QFileInfo info(path);
    if (info.exists() && info.isDir()) {
        changeDirectory(path);
    }
}

void MainWindow::navGoBack()
{
    if (m_navIndex <= 0) return;
    --m_navIndex;
    changeDirectory(m_navHistory.at(m_navIndex), false);
}

void MainWindow::navGoForward()
{
    if (m_navIndex < 0 || m_navIndex >= m_navHistory.size() - 1) return;
    ++m_navIndex;
    changeDirectory(m_navHistory.at(m_navIndex), false);
}

void MainWindow::onRefresh()
{
    if (m_currentPath.isEmpty()) return;

    const QString path = m_currentPath;
    fileSystemModel->setRootPath(QString());
    fileSystemModel->setRootPath(path);
    fileListView->setRootIndex(fileSystemModel->index(path));
    addressEdit->setText(path);
    updateActionEnableState();
}

// ============================================================
// 工具函数
// ============================================================
QString MainWindow::formatSize(qint64 bytes) const
{
    if (bytes < 1024) return tr("%1 B").arg(bytes);

    const double kb = bytes / 1024.0;
    if (kb < 1024.0) return tr("%1 KB").arg(QString::number(kb, 'f', 1));

    const double mb = kb / 1024.0;
    if (mb < 1024.0) return tr("%1 MB").arg(QString::number(mb, 'f', 1));

    const double gb = mb / 1024.0;
    if (gb < 1024.0) return tr("%1 GB").arg(QString::number(gb, 'f', 1));

    const double tb = gb / 1024.0;
    return tr("%1 TB").arg(QString::number(tb, 'f', 1));
}

QStringList MainWindow::selectedFilePaths() const
{
    QStringList out;
    if (!fileListView || !fileSystemModel) return out;
    QItemSelectionModel *sel = fileListView->selectionModel();
    if (!sel) return out;

    const QModelIndexList rows = sel->selectedRows();
    out.reserve(rows.size());
    for (const QModelIndex &idx : rows) {
        if (!idx.isValid()) continue;
        out << fileSystemModel->filePath(idx);
    }
    return out;
}

// ============================================================
// 选择相关
// ============================================================
void MainWindow::onSelectionChanged(const QItemSelection &selected,
                                    const QItemSelection &deselected)
{
    Q_UNUSED(selected);
    Q_UNUSED(deselected);

    if (!selectionLabel) return;

    QItemSelectionModel *sel = fileListView ? fileListView->selectionModel() : nullptr;
    if (!sel || !fileSystemModel) {
        selectionLabel->setText(tr("0 个对象"));
        updateActionEnableState();
        return;
    }

    const QModelIndexList rows = sel->selectedRows();
    int fileCount = 0;
    int dirCount = 0;
    qint64 totalSize = 0;

    for (const QModelIndex &idx : rows) {
        if (!idx.isValid()) continue;
        if (fileSystemModel->isDir(idx)) {
            ++dirCount;
        } else {
            ++fileCount;
            totalSize += fileSystemModel->size(idx);
        }
    }

    if (fileCount == 0 && dirCount == 0) {
        selectionLabel->setText(tr("0 个对象"));
    } else {
        selectionLabel->setText(tr("选中 %1 个文件，%2 个文件夹，共 %3")
                                    .arg(fileCount)
                                    .arg(dirCount)
                                    .arg(formatSize(totalSize)));
    }

    updateActionEnableState();
}

void MainWindow::onSelectAll()
{
    if (!fileListView || !fileSystemModel) return;
    QItemSelectionModel *sel = fileListView->selectionModel();
    if (!sel) return;

    const QModelIndex root = fileListView->rootIndex();
    const int rows = fileSystemModel->rowCount(root);
    if (rows <= 0) return;

    const QModelIndex topLeft     = fileSystemModel->index(0, 0, root);
    const QModelIndex bottomRight = fileSystemModel->index(rows - 1, 0, root);
    if (!topLeft.isValid() || !bottomRight.isValid()) return;

    QItemSelection selection(topLeft, bottomRight);
    sel->select(selection,
                QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
}

void MainWindow::onInvertSelection()
{
    if (!fileListView || !fileSystemModel) return;
    QItemSelectionModel *sel = fileListView->selectionModel();
    if (!sel) return;

    const QModelIndex root = fileListView->rootIndex();
    const int rows = fileSystemModel->rowCount(root);

    for (int r = 0; r < rows; ++r) {
        const QModelIndex idx = fileSystemModel->index(r, 0, root);
        if (!idx.isValid()) continue;
        sel->select(idx, QItemSelectionModel::Toggle
                             | QItemSelectionModel::Rows);
    }
}

// ============================================================
// 打开
// ============================================================
void MainWindow::onOpen()
{
    if (!fileListView) return;
    QItemSelectionModel *sel = fileListView->selectionModel();
    if (!sel) return;

    const QModelIndexList rows = sel->selectedRows();
    if (rows.size() != 1) return;

    openIndex(rows.first());
}

void MainWindow::openIndex(const QModelIndex &index)
{
    if (!index.isValid() || !fileSystemModel) return;

    const QString path = fileSystemModel->filePath(index);
    if (path.isEmpty()) return;

    if (fileSystemModel->isDir(index)) {
        changeDirectory(path);
    } else {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    }
}

// ============================================================
// onCopy（阶段 3 占位，阶段 4 不动）
// ============================================================
void MainWindow::onCopy()
{
}

// ============================================================
// 阶段 4：压缩
// ============================================================
void MainWindow::onAddArchive()
{
    const QStringList sources = selectedFilePaths();
    if (sources.isEmpty()) return;

    // 默认文件名：单文件/单目录用其名 + .zip；多选用 archive.zip
    QString defaultName = QStringLiteral("archive.zip");
    if (sources.size() == 1) {
        const QFileInfo sfi(sources.first());
        defaultName = sfi.fileName() + QStringLiteral(".zip");
    }
    const QString defaultPath = m_currentPath.isEmpty()
                                    ? QDir::homePath() + "/" + defaultName
                                    : QDir(m_currentPath).filePath(defaultName);

    const QString zipPath = QFileDialog::getSaveFileName(
        this, tr("保存压缩包"), defaultPath, tr("Zip 文件 (*.zip)"));
    if (zipPath.isEmpty()) return;

    QElapsedTimer timer;
    timer.start();
    const bool ok = archive_utils::compress(sources, zipPath);
    const qint64 ms = timer.elapsed();

    if (!ok) {
        QMessageBox::warning(this, tr("压缩失败"),
                             tr("压缩过程中发生错误，详见控制台输出。"));
        statusBar()->showMessage(tr("压缩失败（%1 ms）").arg(ms), 5000);
    } else {
        statusBar()->showMessage(
            tr("压缩完成：%1，耗时 %2 ms")
                .arg(QFileInfo(zipPath).fileName()).arg(ms),
            8000);
    }

    if (!m_currentPath.isEmpty()) {
        changeDirectory(m_currentPath, /*recordHistory=*/false);
    }
}

// ============================================================
// 阶段 4：提取
// ============================================================
void MainWindow::onExtract()
{
    if (!fileListView || !fileSystemModel) return;
    QItemSelectionModel *sel = fileListView->selectionModel();
    if (!sel) return;

    const QModelIndexList rows = sel->selectedRows();
    if (rows.size() != 1) return;

    const QModelIndex idx = rows.first();
    if (fileSystemModel->isDir(idx)) return;

    const QString zipPath = fileSystemModel->filePath(idx);
    if (!zipPath.endsWith(".zip", Qt::CaseInsensitive)) {
        QMessageBox::information(this, tr("提示"),
                                 tr("当前只支持 .zip 压缩包。"));
        return;
    }

    const QString destDir = QFileDialog::getExistingDirectory(
        this, tr("选择解压目标目录"),
        m_currentPath.isEmpty() ? QDir::homePath() : m_currentPath);
    if (destDir.isEmpty()) return;

    QElapsedTimer timer;
    timer.start();
    const bool ok = archive_utils::extract(zipPath, destDir);
    const qint64 ms = timer.elapsed();

    if (!ok) {
        QMessageBox::warning(this, tr("提取失败"),
                             tr("提取过程中发生错误（可能包含不安全条目），"
                                "详见控制台输出。"));
        statusBar()->showMessage(tr("提取失败（%1 ms）").arg(ms), 5000);
    } else {
        statusBar()->showMessage(
            tr("提取完成：%1 -> %2，耗时 %3 ms")
                .arg(QFileInfo(zipPath).fileName(), destDir).arg(ms),
            8000);
    }

    if (!m_currentPath.isEmpty()) {
        changeDirectory(m_currentPath, /*recordHistory=*/false);
    }
}

// ============================================================
// 阶段 4：测试
// ============================================================
void MainWindow::onTest()
{
    if (!fileListView || !fileSystemModel) return;
    QItemSelectionModel *sel = fileListView->selectionModel();
    if (!sel) return;

    const QModelIndexList rows = sel->selectedRows();
    if (rows.size() != 1) return;

    const QModelIndex idx = rows.first();
    if (fileSystemModel->isDir(idx)) return;

    const QString zipPath = fileSystemModel->filePath(idx);

    QElapsedTimer timer;
    timer.start();
    QString errMsg;
    const bool ok = archive_utils::test(zipPath, &errMsg);
    const qint64 ms = timer.elapsed();

    if (!ok) {
        QMessageBox::warning(this, tr("测试失败"),
                             tr("%1\n\n耗时 %2 ms")
                                 .arg(errMsg.isEmpty() ? tr("未知错误") : errMsg)
                                 .arg(ms));
        statusBar()->showMessage(tr("测试失败（%1 ms）").arg(ms), 5000);
    } else {
        statusBar()->showMessage(
            tr("测试通过：%1，耗时 %2 ms")
                .arg(QFileInfo(zipPath).fileName()).arg(ms),
            8000);
    }
    // test 不写盘，不刷新目录
}