using System.Drawing;
using System.Windows.Forms;
using AsmInsight.Controls;
using AsmInsight.Models;
using AsmInsight.Services;
using AsmInsight.Theme;

namespace AsmInsight;

public partial class MainForm : Form
{
    private readonly PeParserService _peParser = new();
    private readonly AsmExplainerService _explainer = new();
    private readonly IDisassemblyService _disassembler;

    private PeOverview _overview = SampleData.CreateDefaultOverview();
    private IReadOnlyList<InstructionItem> _instructions = Array.Empty<InstructionItem>();
    private readonly List<DebuggerRailItem> _railItems = new();
    private readonly List<DebuggerInstructionRow> _rows = new();
    private readonly Dictionary<string, RegisterRow> _registerRows = new();
    private readonly Dictionary<string, FlatFlagChip> _flagChips = new();
    private readonly List<Button> _tabButtons = new();
    private string _currentEntry = ".text";
    private uint _nextRva;
    private bool _hasMore;
    private bool _loadingMore;
    private CancellationTokenSource? _loadCts;

    private Label _fileLabel = null!;
    private Label _statusLeft = null!;
    private Label _statusRight = null!;
    private Label _categoryLabel = null!;
    private Label _instLabel = null!;
    private Label _descLabel = null!;
    private Label _pseudoLabel = null!;
    private Label _flagNoteLabel = null!;
    private Label _readsLabel = null!;
    private Label _writesLabel = null!;
    private Label _flowLabel = null!;
    private Label _sideLabel = null!;
    private FlowLayoutPanel _railFlow = null!;
    private FlowLayoutPanel _instructionFlow = null!;
    private FlowLayoutPanel _rightFlow = null!;
    private FlowLayoutPanel _tabsFlow = null!;
    private Panel _viewHost = null!;
    private Control _cpuView = null!;
    private readonly Dictionary<string, Control> _tabViews = new();
    private TextBox _notesBox = null!;
    private TextBox _scriptBox = null!;
    private TextBox _sourceBox = null!;
    private ListView _memoryMapList = null!;
    private ListView _stackList = null!;
    private ListView _symbolList = null!;
    private Button _btnOpen = null!;
    private Button _btnPaste = null!;
    private Button _btnLoadMore = null!;

    public MainForm()
    {
        _disassembler = new DisassemblyService(_explainer);
        BuildUi();
        ApplyOverview(_overview);

        Shown += async (_, _) => await LoadSnippetAsync(".text");
        FormClosed += (_, _) =>
        {
            _loadCts?.Cancel();
            _loadCts?.Dispose();
        };
    }

    private async void OnOpenClick(object? sender, EventArgs e)
    {
        using var dialog = new OpenFileDialog
        {
            Title = "打开 EXE / DLL",
            Filter = "PE 文件 (*.exe;*.dll)|*.exe;*.dll|所有文件 (*.*)|*.*",
            CheckFileExists = true
        };
        if (dialog.ShowDialog(this) != DialogResult.OK) return;

        try
        {
            _btnOpen.Enabled = false;
            var overview = await _peParser.LoadOverviewAsync(dialog.FileName);
            _overview = overview;
            ApplyOverview(overview);

            if (overview.IsManaged)
            {
                MessageBox.Show(this,
                    "检测到 .NET / CLR 程序集：其中通常是 IL 字节码，而不是原生 x86/x64 机器码。\n" +
                    "当前框架主要针对原生 PE 机器码做按需反汇编。",
                    "托管程序集提示", MessageBoxButtons.OK, MessageBoxIcon.Information);
            }

            var first = overview.Sections.FirstOrDefault(s =>
                            s.IsExecutable && s.Name.Equals(".text", StringComparison.OrdinalIgnoreCase))
                        ?? overview.Sections.FirstOrDefault(s => s.IsExecutable)
                        ?? overview.Sections.FirstOrDefault();
            if (first != null)
            {
                SelectRail(first.Name);
                await LoadSnippetAsync(first.Name);
            }
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, $"打开文件失败：{ex.Message}", "ASM Insight",
                MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
        finally
        {
            _btnOpen.Enabled = true;
        }
    }

    private void OnPasteClick(object? sender, EventArgs e)
    {
        MessageBox.Show(this,
            "「粘贴汇编」入口已预留。\n后续可打开多行文本框，把文本按行传给 AsmExplainerService.Explain。",
            "ASM Insight", MessageBoxButtons.OK, MessageBoxIcon.Information);
    }

    private async void OnLoadMoreClick(object? sender, EventArgs e)
    {
        if (_loadingMore) return;
        if (!_hasMore)
        {
            _statusLeft.Text = "当前片段已全部加载完成";
            return;
        }
        await LoadSnippetAsync(_currentEntry, append: true);
    }

    private void UpdateLoadMoreState()
    {
        if (_btnLoadMore == null) return;
        _btnLoadMore.Enabled = _hasMore && !_loadingMore;
        _btnLoadMore.Text = _loadingMore
            ? "正在加载下一批..."
            : _hasMore
                ? "加载更多片段（下一批最多 2048 条 / 64KB）"
                : "已加载完当前片段";
    }

    private void OnTabClick(object? sender, EventArgs e)
    {
        if (sender is not Button clicked) return;
        SwitchToTab(clicked.Text);
        _statusLeft.Text = clicked.Text == "CPU"
            ? "CPU 视图：左侧反汇编、右侧寄存器与 RFLAGS，底部显示当前指令解释"
            : $"已切换到「{clicked.Text}」视图";
    }

    private void SwitchToTab(string tabName)
    {
        foreach (var tab in _tabButtons)
        {
            var active = tab.Text == tabName;
            tab.BackColor = active ? BrightTheme.Selection : BrightTheme.Background;
            tab.Font = active ? BrightTheme.FontMedium : BrightTheme.FontBody;
        }
        if (_viewHost == null) return;
        foreach (var pair in _tabViews)
        {
            pair.Value.Visible = pair.Key == tabName;
        }
    }

    private static void ClearControls(Control.ControlCollection controls)
    {
        var old = controls.Cast<Control>().ToArray();
        controls.Clear();
        foreach (var control in old) control.Dispose();
    }

    private void ApplyOverview(PeOverview overview)
    {
        _fileLabel.Text = $"{overview.FileName} · {overview.Architecture}";
        _railFlow.SuspendLayout();
        ClearControls(_railFlow.Controls);
        _railItems.Clear();

        AddRailTitle("节区");
        foreach (var section in overview.Sections)
        {
            AddRailButton(section.Name, section.Name);
        }

        AddRailTitle("函数");
        foreach (var function in overview.Functions)
        {
            AddRailButton(function.Name, function.Name);
        }
        _railFlow.ResumeLayout();
        LayoutRailItems();

        // 加载新文件时清空上一个文件的指令和右侧寄存器状态，避免残留旧数据。
        if (_instructionFlow != null)
        {
            _instructionFlow.SuspendLayout();
            ClearControls(_instructionFlow.Controls);
            _rows.Clear();
            _instructionFlow.ResumeLayout();
        }
        _instructions = Array.Empty<InstructionItem>();
        _nextRva = 0;
        _hasMore = false;
        _loadingMore = false;
        UpdateLoadMoreState();
        ClearDetail();
        ResetRegisterPanel();
        RefreshAuxViews(overview);
        SwitchToTab("CPU");

        _statusLeft.Text = "只读取节区列表与入口；点击左侧节区或函数后再解析当前片段";
        _statusRight.Text = overview.IsManaged ? "托管程序集" : "尚未解析指令";
    }

    private void ResetRegisterPanel()
    {
        foreach (var pair in _registerRows)
        {
            pair.Value.ValueText = pair.Key == "RFLAGS"
                ? "0000000000000202"
                : "0000000000000000";
            pair.Value.Highlighted = false;
            pair.Value.Invalidate();
        }
        foreach (var chip in _flagChips.Values)
        {
            chip.Affected = false;
            chip.Invalidate();
        }
    }

    private void RefreshAuxViews(PeOverview overview)
    {
        if (_memoryMapList != null)
        {
            _memoryMapList.BeginUpdate();
            _memoryMapList.Items.Clear();
            foreach (var section in overview.Sections)
            {
                var item = new ListViewItem(section.Name);
                item.SubItems.Add($"0x{section.VirtualAddress:X8}");
                item.SubItems.Add($"0x{section.VirtualSize:X}");
                item.SubItems.Add($"0x{section.RawOffset:X}");
                item.SubItems.Add($"0x{section.RawSize:X}");
                item.SubItems.Add(section.IsExecutable ? "是" : "否");
                _memoryMapList.Items.Add(item);
            }
            _memoryMapList.EndUpdate();
        }

        if (_stackList != null)
        {
            _stackList.BeginUpdate();
            _stackList.Items.Clear();
            foreach (var function in overview.Functions)
            {
                var address = overview.ImageBase != 0
                    ? $"0x{overview.ImageBase + function.Rva:X16}"
                    : $"0x{function.Rva:X8}";
                var item = new ListViewItem(function.Name);
                item.SubItems.Add(address);
                item.SubItems.Add("静态入口 / 导出函数");
                _stackList.Items.Add(item);
            }
            if (_stackList.Items.Count == 0)
            {
                _stackList.Items.Add(new ListViewItem("(当前未发现函数入口)"));
            }
            _stackList.EndUpdate();
        }

        if (_symbolList != null)
        {
            _symbolList.BeginUpdate();
            _symbolList.Items.Clear();
            foreach (var section in overview.Sections)
            {
                var item = new ListViewItem(section.Name);
                item.SubItems.Add($"0x{section.VirtualAddress:X8}");
                item.SubItems.Add(section.IsExecutable ? "代码节区" : "数据节区");
                _symbolList.Items.Add(item);
            }
            foreach (var function in overview.Functions)
            {
                var address = overview.ImageBase != 0
                    ? $"0x{overview.ImageBase + function.Rva:X16}"
                    : $"0x{function.Rva:X8}";
                var item = new ListViewItem(function.Name);
                item.SubItems.Add(address);
                item.SubItems.Add("入口 / 导出");
                _symbolList.Items.Add(item);
            }
            _symbolList.EndUpdate();
        }

        if (_notesBox != null)
        {
            _notesBox.Text =
                $"文件：{overview.FileName}\r\n" +
                $"架构：{overview.Architecture}\r\n" +
                $"入口 RVA：{overview.EntryPointRva}\r\n" +
                $"托管程序集：{(overview.IsManaged ? "是" : "否")}\r\n\r\n" +
                "在左侧点击节区或函数开始按需解析。\r\n这里可以记录分析过程与备注。";
        }
    }

    private void AddRailTitle(string text)
    {
        _railFlow.Controls.Add(new Label
        {
            Text = text,
            Font = BrightTheme.FontMedium,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.SurfaceMuted,
            Height = 19,
            Width = Math.Max(80, _railFlow.ClientSize.Width - 4),
            TextAlign = ContentAlignment.MiddleLeft,
            Padding = new Padding(6, 0, 0, 0),
            Margin = new Padding(0, 4, 0, 2)
        });
    }

    private void AddRailButton(string text, string key)
    {
        var item = new DebuggerRailItem
        {
            Text = text,
            ItemKey = key,
            Width = Math.Max(80, _railFlow.ClientSize.Width - 16),
            Margin = new Padding(0)
        };
        item.Click += async (_, _) =>
        {
            SelectRail(item.ItemKey);
            await LoadSnippetAsync(item.ItemKey);
        };
        _railFlow.Controls.Add(item);
        _railItems.Add(item);
    }

    private void LayoutRailItems()
    {
        if (_railFlow == null) return;
        var width = Math.Max(80, _railFlow.ClientSize.Width - 16);
        foreach (Control control in _railFlow.Controls) control.Width = width;
    }

    private void SelectRail(string key)
    {
        foreach (var item in _railItems)
        {
            item.Selected = item.ItemKey == key;
            item.Invalidate();
        }
        _currentEntry = key;
    }

    private async Task LoadSnippetAsync(string entryName, bool append = false)
    {
        if (!append)
        {
            _loadCts?.Cancel();
            _loadCts?.Dispose();
            _loadCts = new CancellationTokenSource();
        }
        _loadCts ??= new CancellationTokenSource();
        var token = _loadCts.Token;

        _loadingMore = append;
        UpdateLoadMoreState();
        _statusLeft.Text = append
            ? $"正在加载 {entryName} 下一批指令..."
            : $"正在按需解析 {entryName} 当前片段...";
        try
        {
            if (_overview.IsManaged && File.Exists(_overview.FilePath))
            {
                ClearControls(_instructionFlow.Controls);
                _rows.Clear();
                _instructions = Array.Empty<InstructionItem>();
                _nextRva = 0;
                _hasMore = false;
                ClearDetail();
                ResetRegisterPanel();
                _statusRight.Text = $"当前片段：{entryName} · 0 条";
                _statusLeft.Text = "检测到 .NET / CLR 程序集：其中通常是 IL 字节码，未按原生 x86/x64 机器码反汇编";
                return;
            }

            var chunk = await _disassembler.LoadChunkAsync(
                _overview, entryName, append ? _nextRva : 0, token);
            if (token.IsCancellationRequested) return;

            var items = chunk.Instructions;
            _nextRva = chunk.NextRva;
            _hasMore = chunk.HasMore;
            _instructions = items;

            if (append)
            {
                var oldCount = _rows.Count;
                AppendInstructionRows(items);
                if (items.Count > 0 && oldCount < _rows.Count)
                {
                    _instructionFlow.ScrollControlIntoView(_rows[oldCount]);
                }
                _statusRight.Text = $"当前片段：{entryName} · 已加载 {_rows.Count} 条";
                _statusLeft.Text = items.Count > 0
                    ? $"本批追加 {items.Count} 条，共 {_rows.Count} 条；继续点击可加载下一批"
                    : "当前片段没有更多可解析的指令";
            }
            else
            {
                BuildInstructionRows(items);
                _statusRight.Text = $"当前片段：{entryName} · {items.Count} 条";
                _statusLeft.Text = items.Count > 0
                    ? "只解析用户点击的片段，其余代码保持未解析"
                    : "该节区没有可反汇编的可执行代码（非代码节区或入口为空）";

                if (_rows.Count > 0)
                {
                    var defaultIndex = 0;
                    if (entryName.Equals(".text", StringComparison.OrdinalIgnoreCase) ||
                        entryName.Equals("entry", StringComparison.OrdinalIgnoreCase))
                    {
                        var cmpIndex = _rows.FindIndex(r =>
                            r.Item?.Code.Contains("cmp", StringComparison.OrdinalIgnoreCase) == true);
                        if (cmpIndex >= 0) defaultIndex = cmpIndex;
                    }
                    SelectRow(defaultIndex);
                }
                else
                {
                    ClearDetail();
                    ResetRegisterPanel();
                }
            }
        }
        catch (OperationCanceledException)
        {
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, $"解析片段失败：{ex.Message}", "ASM Insight",
                MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
        finally
        {
            _loadingMore = false;
            UpdateLoadMoreState();
        }
    }

    private void BuildInstructionRows(IReadOnlyList<InstructionItem> items)
    {
        _instructionFlow.SuspendLayout();
        ClearControls(_instructionFlow.Controls);
        _rows.Clear();
        AppendRowsCore(items);
        _instructionFlow.ResumeLayout();
    }

    private void AppendInstructionRows(IReadOnlyList<InstructionItem> items)
    {
        _instructionFlow.SuspendLayout();
        AppendRowsCore(items);
        _instructionFlow.ResumeLayout();
    }

    private void AppendRowsCore(IReadOnlyList<InstructionItem> items)
    {
        var width = Math.Max(300, _instructionFlow.ClientSize.Width -
                                  SystemInformation.VerticalScrollBarWidth);
        foreach (var item in items)
        {
            var row = new DebuggerInstructionRow
            {
                Item = item,
                AddressText = item.Address,
                BytesText = item.Bytes,
                CodeText = item.Code,
                SummaryText = item.Summary,
                Width = width,
                Margin = new Padding(0)
            };
            row.Click += (_, _) => SelectInstructionRow(row);
            _instructionFlow.Controls.Add(row);
            _rows.Add(row);
        }
    }

    private void OnInstructionFlowResize(object? sender, EventArgs e)
    {
        if (_instructionFlow == null) return;
        var width = Math.Max(300, _instructionFlow.ClientSize.Width -
                                  SystemInformation.VerticalScrollBarWidth);
        foreach (var row in _rows) row.Width = width;
    }

    private void OnRightFlowResize(object? sender, EventArgs e)
    {
        if (_rightFlow == null) return;
        var width = Math.Max(200, _rightFlow.ClientSize.Width - 4);
        foreach (Control control in _rightFlow.Controls)
        {
            if (control is TableLayoutPanel or RegisterRow or Label or FlatFlagChip)
            {
                control.Width = width;
            }
        }
    }

    private void SelectInstructionRow(DebuggerInstructionRow selected)
    {
        foreach (var row in _rows)
        {
            row.Selected = ReferenceEquals(row, selected);
            row.Invalidate();
        }
        if (selected.Item != null) ApplyInstruction(selected.Item);
    }

    private void SelectRow(int index)
    {
        if (index < 0 || index >= _rows.Count) return;
        SelectInstructionRow(_rows[index]);
    }

    private void ApplyInstruction(InstructionItem item)
    {
        _categoryLabel.Text = item.Category;
        _instLabel.Text = item.Code;
        _descLabel.Text = item.Description;
        _pseudoLabel.Text = $"伪代码：{item.PseudoCode}";
        _flagNoteLabel.Text = $"RFLAGS 影响：{item.FlagNote}";
        _readsLabel.Text = $"读取：{item.Reads}";
        _writesLabel.Text = $"写入：{item.Writes}";
        _flowLabel.Text = $"控制流：{item.ControlFlow}";
        _sideLabel.Text = $"内存 / 栈：{item.MemorySideEffect}";

        var affected = new HashSet<string>(item.AffectedFlags, StringComparer.OrdinalIgnoreCase);
        foreach (var pair in _flagChips)
        {
            pair.Value.Affected = affected.Contains(pair.Key);
            pair.Value.Invalidate();
        }

        var readWrite = $"{item.Reads} {item.Writes}";
        foreach (var pair in _registerRows)
        {
            var name = pair.Key;
            bool highlighted;
            if (name == "RFLAGS")
            {
                highlighted = affected.Count > 0 ||
                              readWrite.Contains("RFLAGS", StringComparison.OrdinalIgnoreCase) ||
                              readWrite.Contains("flag", StringComparison.OrdinalIgnoreCase);
            }
            else
            {
                highlighted = ContainsRegister(readWrite, name);
            }
            pair.Value.Highlighted = highlighted;
            pair.Value.Invalidate();
        }

        _statusLeft.Text = $"已选择：{item.Address}  {item.Code}";
    }

    private static bool ContainsRegister(string text, string register)
    {
        var index = 0;
        while ((index = text.IndexOf(register, index, StringComparison.OrdinalIgnoreCase)) >= 0)
        {
            var beforeOk = index == 0 || !char.IsLetterOrDigit(text[index - 1]);
            var after = index + register.Length;
            var afterOk = after >= text.Length || !char.IsLetterOrDigit(text[after]);
            if (beforeOk && afterOk) return true;
            index += register.Length;
        }
        return false;
    }

    private void ClearDetail()
    {
        _categoryLabel.Text = "指令";
        _instLabel.Text = "请选择指令";
        _descLabel.Text = "点击中间任意一条指令，这里会显示它做了什么、影响的标志位以及读写内容。";
        _pseudoLabel.Text = "伪代码：—";
        _flagNoteLabel.Text = "RFLAGS 影响：—";
        _readsLabel.Text = "读取：—";
        _writesLabel.Text = "写入：—";
        _flowLabel.Text = "控制流：—";
        _sideLabel.Text = "内存 / 栈：—";
        foreach (var chip in _flagChips.Values) chip.Affected = false;
        foreach (var row in _registerRows.Values) row.Highlighted = false;
        foreach (var chip in _flagChips.Values) chip.Invalidate();
        foreach (var row in _registerRows.Values) row.Invalidate();
    }
}
