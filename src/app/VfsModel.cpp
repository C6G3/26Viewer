#include "VfsModel.hpp"

#include "Icons.hpp"
#include "QtConvert.hpp"

#include <QDateTime>
#include <QDir>
#include <QLocale>
#include <QMimeData>

namespace viewer::app {

namespace {

QString sizeText(std::uint64_t bytes)
{
    return QLocale().formattedDataSize(static_cast<qint64>(bytes), 1, QLocale::DataSizeTraditionalFormat);
}

/// A game shows its own .exe icon at the top of the tree; otherwise a generic gamepad.
QIcon gameIcon(const Session& session)
{
    const QIcon icon = icons::ofFile(session.source / session.game->info().executable);
    return icon.isNull() ? icons::theme(QIcon::ThemeIcon::InputGaming, QStyle::SP_DirIcon) : icon;
}

/// Of a folder or archive that was opened. A car or a track in one file has the icon of its kind.
QIcon sourceIcon(const VfsNode& top)
{
    if (top.isBundle())
        return {};
    return top.kind() == VfsNode::Kind::Archive ? icons::archive() : icons::folder();
}

/// What it is called. A single file lies in the folder that it has on the disk, only that nothing else of that is shown.
QString sourceName(const std::filesystem::path& source, const Vfs& vfs)
{
    const auto& children = vfs.root().children();
    const bool isFile = vfs.directory().empty() && !children.empty() && children.front()->isFile();
    const std::filesystem::path place = isFile ? source.parent_path() : source;
    return toQString(place.has_filename() ? place.filename() : place);
}

} // namespace

/// The tree's top-level rows: the main mount, then everything opened alongside it.
VfsModel::Root mainRoot(const Session& session)
{
    const QString where = QDir::toNativeSeparators(toQString(session.source));
    const QString label = session.game ? session.title() : sourceName(session.source, session.vfs);
    return {&session.top(), label, where, session.game ? gameIcon(session) : sourceIcon(session.top())};
}

VfsModel::Root extraRoot(const Session::Extra& extra)
{
    return {extra.top, sourceName(extra.source, *extra.vfs), QDir::toNativeSeparators(toQString(extra.source)), sourceIcon(*extra.top)};
}

VfsModel::VfsModel(QObject* parent) : QAbstractItemModel(parent) {}

void VfsModel::setRoots(std::vector<Root> roots, const ContentRegistry* content)
{
    beginResetModel();
    m_roots = std::move(roots);
    m_content = content;
    endResetModel();
}

void VfsModel::appendRoot(Root root)
{
    const int row = static_cast<int>(m_roots.size());
    beginInsertRows({}, row, row);
    m_roots.push_back(std::move(root));
    endInsertRows();
}

void VfsModel::removeRoot(int row)
{
    if (row < 0 || row >= static_cast<int>(m_roots.size()))
        return;
    beginRemoveRows({}, row, row);
    m_roots.erase(m_roots.begin() + row);
    endRemoveRows();
}

int VfsModel::rootRow(const VfsNode* node) const
{
    for (std::size_t i = 0; i < m_roots.size(); ++i)
        if (m_roots[i].node == node)
            return static_cast<int>(i);
    return -1;
}

const VfsNode* VfsModel::topOf(const VfsNode* node) const
{
    while (node && !isRoot(node))
        node = node->parent();
    return node;
}

const VfsNode* VfsModel::nodeFromIndex(const QModelIndex& index)
{
    return index.isValid() ? static_cast<const VfsNode*>(index.internalPointer()) : nullptr;
}

QModelIndex VfsModel::indexForNode(const VfsNode* node, int column) const
{
    if (!node)
        return {};
    if (const int row = rootRow(node); row >= 0)
        return createIndex(row, column, const_cast<VfsNode*>(node));
    if (!node->parent() || !topOf(node)) // not shown (e.g. the folder around a mounted archive)
        return {};
    return createIndex(static_cast<int>(node->row()), column, const_cast<VfsNode*>(node));
}

QModelIndex VfsModel::index(int row, int column, const QModelIndex& parent) const
{
    if (column < 0 || column >= ColumnCount || row < 0)
        return {};
    if (!parent.isValid()) // top-level rows: the mounts
        return row < static_cast<int>(m_roots.size())
                   ? createIndex(row, column, const_cast<VfsNode*>(m_roots[static_cast<std::size_t>(row)].node))
                   : QModelIndex{};
    const VfsNode* p = nodeFromIndex(parent);
    if (!p || static_cast<std::size_t>(row) >= p->children().size())
        return {};
    return createIndex(row, column, const_cast<VfsNode*>(p->children()[static_cast<std::size_t>(row)].get()));
}

QModelIndex VfsModel::parent(const QModelIndex& child) const
{
    const VfsNode* node = nodeFromIndex(child);
    if (!node || isRoot(node) || !node->parent())
        return {};
    const VfsNode* p = node->parent();
    const int rootIndex = rootRow(p);
    return createIndex(rootIndex >= 0 ? rootIndex : static_cast<int>(p->row()), 0, const_cast<VfsNode*>(p));
}

int VfsModel::rowCount(const QModelIndex& parent) const
{
    if (parent.column() > 0)
        return 0;
    if (!parent.isValid())
        return static_cast<int>(m_roots.size());
    const VfsNode* p = nodeFromIndex(parent);
    return p ? static_cast<int>(p->children().size()) : 0;
}

int VfsModel::columnCount(const QModelIndex&) const
{
    return ColumnCount;
}

QVariant VfsModel::data(const QModelIndex& index, int role) const
{
    const VfsNode* node = nodeFromIndex(index);
    if (!node)
        return {};

    if (role == NodeRole)
        return QVariant::fromValue(static_cast<const void*>(node));

    const auto typeInfo = [&] {
        return m_content ? m_content->fileTypes().lookup(node->name()) : FileTypeInfo{};
    };

    const int rootIndex = rootRow(node);
    const Root* root = rootIndex >= 0 ? &m_roots[static_cast<std::size_t>(rootIndex)] : nullptr;
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case Name: return root ? root->label : toQString(node->name());
        case Type:
            if (node->kind() == VfsNode::Kind::Folder)
                return tr("Folder");
            if (node->kind() == VfsNode::Kind::Archive)
                return tr("%1 (%Ln file(s))", nullptr, static_cast<int>(node->fileCount()))
                    .arg(toQString(node->archive() ? node->archive()->formatName() : "Archive"));
            return toQString(typeInfo().description);
        case Size: return sizeText(node->size());
        case Packed:
            return node->packedSize() == node->size() && node->kind() == VfsNode::Kind::File && !node->archive()
                       ? QVariant{}
                       : QVariant(sizeText(node->packedSize()));
        case Modified:
            if (const auto& t = node->modified()) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t->time_since_epoch());
                return QLocale().toString(QDateTime::fromMSecsSinceEpoch(ms.count()), QLocale::ShortFormat);
            }
            return {};
        }
        break;
    case SortRole:
        switch (index.column()) {
        case Name: return toQString(node->name()).toLower();
        case Type: return data(index, Qt::DisplayRole);
        case Size: return QVariant::fromValue<qulonglong>(node->size());
        case Packed: return QVariant::fromValue<qulonglong>(node->packedSize());
        case Modified:
            return node->modified() ? QVariant::fromValue<qint64>(node->modified()->time_since_epoch().count())
                                    : QVariant::fromValue<qint64>(0);
        }
        break;
    case Qt::DecorationRole:
        if (index.column() != Name)
            return {};
        if (root && !root->icon.isNull())
            return root->icon;
        switch (node->kind()) {
        case VfsNode::Kind::Folder: return icons::folder();
        case VfsNode::Kind::Archive:
            return node->isBundle() ? icons::forCategory(typeInfo().category) : icons::archive();
        case VfsNode::Kind::File: return icons::forCategory(typeInfo().category);
        }
        break;
    case Qt::TextAlignmentRole:
        if (index.column() == Size || index.column() == Packed)
            return QVariant::fromValue(Qt::AlignRight | Qt::AlignVCenter);
        break;
    case Qt::ToolTipRole:
        if (index.column() == Name)
            return root ? root->tooltip : toQString(node->virtualPath());
        break;
    }
    return {};
}

QVariant VfsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Name: return tr("Name");
    case Type: return tr("Type");
    case Size: return tr("Size");
    case Packed: return tr("Packed");
    case Modified: return tr("Modified");
    }
    return {};
}

Qt::ItemFlags VfsModel::flags(const QModelIndex& index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
}

QStringList VfsModel::mimeTypes() const
{
    return {QStringLiteral("text/plain")};
}

QMimeData* VfsModel::mimeData(const QModelIndexList& indexes) const
{
    QStringList paths;
    for (const auto& index : indexes)
        if (index.column() == Name)
            if (const VfsNode* node = nodeFromIndex(index))
                paths << toQString(node->virtualPath());
    auto* mime = new QMimeData();
    mime->setText(paths.join('\n'));
    return mime;
}

// ---- Following a tree ------------------------------------------------------------------------

void VfsModel::aboutToInsert(const VfsNode& parent, std::size_t first, std::size_t count)
{
    const QModelIndex index = indexForNode(&parent);
    m_isShown = index.isValid();
    if (m_isShown)
        beginInsertRows(index, static_cast<int>(first), static_cast<int>(first + count) - 1);
}

void VfsModel::inserted()
{
    if (m_isShown)
        endInsertRows();
}

void VfsModel::aboutToRemove(const VfsNode& parent, std::size_t first, std::size_t count)
{
    const QModelIndex index = indexForNode(&parent);
    m_isShown = index.isValid();
    if (m_isShown)
        beginRemoveRows(index, static_cast<int>(first), static_cast<int>(first + count) - 1);
}

void VfsModel::removed()
{
    if (m_isShown)
        endRemoveRows();
}

void VfsModel::changed(const VfsNode& node)
{
    if (const QModelIndex index = indexForNode(&node); index.isValid())
        emit dataChanged(index, indexForNode(&node, ColumnCount - 1));
}

// ---- Filter / sort proxy ----------------------------------------------------------------

VfsFilterModel::VfsFilterModel(QObject* parent) : QSortFilterProxyModel(parent)
{
    setSortRole(VfsModel::SortRole);
}

void VfsFilterModel::setSearch(const QString& text)
{
    // (Qt could look for the folders around a match by itself, but goes through everything below them again for every row.)
    beginFilterChange();
    m_search = text;
    m_found.clear();
    if (!text.isEmpty() && sourceModel())
        for (int row = 0; row < sourceModel()->rowCount(); ++row)
            if (const VfsNode* root = VfsModel::nodeFromIndex(sourceModel()->index(row, VfsModel::Name)))
                find(*root);
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

int VfsFilterModel::find(const VfsNode& node)
{
    int count = node.isReadable() && toQString(node.name()).contains(m_search, Qt::CaseInsensitive) ? 1 : 0;
    for (const auto& child : node.children())
        count += find(*child);
    if (count > 0)
        m_found.emplace(&node, count);
    return count;
}

int VfsFilterModel::found(const VfsNode* folder) const
{
    const auto known = m_found.find(folder);
    return known == m_found.end() ? 0 : known->second;
}

void VfsFilterModel::setContainersOnly(bool on)
{
    beginFilterChange();
    m_containersOnly = on;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

bool VfsFilterModel::lessThan(const QModelIndex& left, const QModelIndex& right) const
{
    if (!left.parent().isValid() && !right.parent().isValid())
        return left.row() < right.row(); // top-level mounts stay in the order they were opened
    const VfsNode* a = VfsModel::nodeFromIndex(left);
    const VfsNode* b = VfsModel::nodeFromIndex(right);
    if (a && b && a->isReadable() != b->isReadable()) {
        // Folders and archives stay on top in both sort directions.
        const bool ascending = sortOrder() == Qt::AscendingOrder;
        return ascending ? b->isReadable() : a->isReadable();
    }
    return QSortFilterProxyModel::lessThan(left, right);
}

bool VfsFilterModel::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const
{
    const QModelIndex index = sourceModel()->index(sourceRow, VfsModel::Name, sourceParent);
    const VfsNode* node = VfsModel::nodeFromIndex(index);
    if (m_containersOnly)
        return node && node->isContainer();
    return m_search.isEmpty() || m_found.contains(node);
}

} // namespace viewer::app
