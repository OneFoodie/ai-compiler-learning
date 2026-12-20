using System.Drawing;
using System.Windows.Forms;
using AsmInsight.Controls;
using AsmInsight.Theme;

namespace AsmInsight;

public partial class MainForm
{
    private void BuildUi()
    {
        DoubleBuffered = true;
        AutoScaleMode = AutoScaleMode.Dpi;
        Text = "ASM Insight · 汇编逐条解释器";
        MinimumSize = new Size(1200, 720);
        Size = new Size(1380, 820);
        StartPosition = FormStartPosition.CenterScreen;
        BackColor = BrightTheme.Background;
        Font = BrightTheme.FontBody;
        Padding = new Padding(0);

        var root = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 4,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 30));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 140));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 22));
        Controls.Add(root);

        root.Controls.Add(BuildTopStrip(), 0, 0);

        _viewHost = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        _cpuView = BuildWorkspace();
        _viewHost.Controls.Add(_cpuView);
        BuildAuxViews();
        root.Controls.Add(_viewHost, 0, 1);
        root.Controls.Add(BuildDetailPanel(), 0, 2);
        root.Controls.Add(BuildStatusBar(), 0, 3);
    }

    private void BuildAuxViews()
    {
        _tabViews["CPU"] = _cpuView;

        _notesBox = CreateAuxTextBox("在左侧点击节区或函数开始按需解析。\r\n这里可以记录分析过程与备注。");
        _tabViews["笔记"] = WrapAuxTextBox("笔记", _notesBox);

        _memoryMapList = CreateAuxListView(new[]
        {
            ("节区", 110), ("虚拟地址", 150), ("虚拟大小", 100),
            ("文件偏移", 100), ("原始大小", 100), ("可执行", 70)
        });
        _tabViews["内存布局"] = WrapAuxList("内存布局 · 节区列表（来自 PE 头，仅打开文件时读取）", _memoryMapList);

        _stackList = CreateAuxListView(new[]
        {
            ("函数", 180), ("地址", 180), ("说明", 220)
        });
        _tabViews["调用堆栈"] = WrapAuxList("调用堆栈 · 静态视图（未运行调试，无运行时栈帧）", _stackList);

        var sehPanel = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0)
        };
        sehPanel.Controls.Add(new Label
        {
            Dock = DockStyle.Fill,
            Text = "当前为静态解析模式，未连接调试器，暂无线程运行时 SEH 链。",
            Font = BrightTheme.FontBody,
            ForeColor = BrightTheme.TextMuted,
            BackColor = BrightTheme.Background,
            TextAlign = ContentAlignment.MiddleCenter
        });
        _tabViews["SEH 链"] = sehPanel;

        _scriptBox = CreateAuxTextBox("; 脚本面板已预留\r\n; 后续可在此编写批量指令解释或扫描规则");
        _tabViews["脚本"] = WrapAuxTextBox("脚本", _scriptBox);

        _symbolList = CreateAuxListView(new[]
        {
            ("名称", 200), ("地址", 180), ("类型", 160)
        });
        _tabViews["符号"] = WrapAuxList("符号 · 节区 / 入口函数", _symbolList);

        _sourceBox = CreateAuxTextBox("源代码面板已预留：后续可加载对应源码文件，并与反汇编指令关联显示。");
        _tabViews["源代码"] = WrapAuxTextBox("源代码", _sourceBox);

        foreach (var pair in _tabViews)
        {
            var view = pair.Value;
            if (ReferenceEquals(view, _cpuView)) continue;
            view.Dock = DockStyle.Fill;
            view.Visible = false;
            _viewHost.Controls.Add(view);
        }
    }

    private static TextBox CreateAuxTextBox(string text)
    {
        return new TextBox
        {
            Dock = DockStyle.Fill,
            Multiline = true,
            ScrollBars = ScrollBars.Vertical,
            BorderStyle = BorderStyle.None,
            BackColor = BrightTheme.Background,
            ForeColor = BrightTheme.Text,
            Font = BrightTheme.FontMono,
            Text = text,
            Margin = new Padding(0)
        };
    }

    private static Control WrapAuxTextBox(string title, TextBox box)
    {
        var panel = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Padding = new Padding(8),
            Margin = new Padding(0)
        };
        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 20));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        layout.Controls.Add(new Label
        {
            Text = title,
            Font = BrightTheme.FontMedium,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.Background,
            Dock = DockStyle.Fill,
            TextAlign = ContentAlignment.MiddleLeft,
            Margin = new Padding(0)
        }, 0, 0);
        layout.Controls.Add(box, 0, 1);
        panel.Controls.Add(layout);
        return panel;
    }

    private static ListView CreateAuxListView((string Title, int Width)[] columns)
    {
        var list = new ListView
        {
            Dock = DockStyle.Fill,
            View = View.Details,
            FullRowSelect = true,
            GridLines = false,
            BorderStyle = BorderStyle.None,
            BackColor = BrightTheme.Background,
            ForeColor = BrightTheme.Text,
            Font = BrightTheme.FontMonoSmall,
            MultiSelect = false,
            HideSelection = false
        };
        foreach (var column in columns)
        {
            list.Columns.Add(column.Title, column.Width);
        }
        return list;
    }

    private static Control WrapAuxList(string title, ListView list)
    {
        var panel = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Padding = new Padding(6, 4, 6, 4),
            Margin = new Padding(0)
        };
        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 22));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        layout.Controls.Add(new Label
        {
            Text = title,
            Font = BrightTheme.FontSmall,
            ForeColor = BrightTheme.TextMuted,
            BackColor = BrightTheme.Background,
            Dock = DockStyle.Fill,
            TextAlign = ContentAlignment.MiddleLeft,
            Margin = new Padding(0)
        }, 0, 0);
        layout.Controls.Add(list, 0, 1);
        panel.Controls.Add(layout);
        return panel;
    }

    private Control BuildTopStrip()
    {
        var wrapper = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        var line = new Panel
        {
            Dock = DockStyle.Bottom,
            Height = 1,
            BackColor = BrightTheme.SoftDivider
        };
        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 3,
            RowCount = 1,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));

        _tabsFlow = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill,
            FlowDirection = FlowDirection.LeftToRight,
            WrapContents = false,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(4, 0, 0, 0)
        };
        var tabNames = new[] { "CPU", "笔记", "内存布局", "调用堆栈", "SEH 链", "脚本", "符号", "源代码" };
        for (var i = 0; i < tabNames.Length; i++)
        {
            var active = i == 0;
            var tab = new Button
            {
                Text = tabNames[i],
                FlatStyle = FlatStyle.Flat,
                BackColor = active ? BrightTheme.Selection : BrightTheme.Background,
                ForeColor = BrightTheme.Text,
                Font = active ? BrightTheme.FontMedium : BrightTheme.FontBody,
                AutoSize = true,
                Height = 27,
                Padding = new Padding(8, 0, 8, 0),
                Margin = new Padding(0, 2, 0, 0),
                Cursor = Cursors.Hand
            };
            tab.FlatAppearance.BorderSize = 0;
            tab.FlatAppearance.MouseOverBackColor = BrightTheme.Hover;
            tab.FlatAppearance.MouseDownBackColor = BrightTheme.Selection;
            tab.Click += OnTabClick;
            _tabButtons.Add(tab);
            _tabsFlow.Controls.Add(tab);
        }

        _fileLabel = new Label
        {
            Text = "c_advanced.exe · x64",
            Font = BrightTheme.FontMonoSmall,
            ForeColor = BrightTheme.TextMuted,
            BackColor = BrightTheme.Background,
            AutoSize = true,
            Margin = new Padding(0, 7, 10, 0),
            Anchor = AnchorStyles.Right
        };

        var actions = new FlowLayoutPanel
        {
            AutoSize = true,
            WrapContents = false,
            FlowDirection = FlowDirection.LeftToRight,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0),
            Anchor = AnchorStyles.Right
        };
        _btnOpen = CreateFlatButton("打开 EXE / DLL");
        _btnPaste = CreateFlatButton("粘贴汇编");
        _btnOpen.Click += OnOpenClick;
        _btnPaste.Click += OnPasteClick;
        actions.Controls.Add(_btnOpen);
        actions.Controls.Add(_btnPaste);

        layout.Controls.Add(_tabsFlow, 0, 0);
        layout.Controls.Add(_fileLabel, 1, 0);
        layout.Controls.Add(actions, 2, 0);
        wrapper.Controls.Add(layout);
        wrapper.Controls.Add(line);
        return wrapper;
    }

    private static Button CreateFlatButton(string text)
    {
        var button = new Button
        {
            Text = text,
            FlatStyle = FlatStyle.Flat,
            BackColor = BrightTheme.SurfaceMuted,
            ForeColor = BrightTheme.Text,
            Font = BrightTheme.FontBody,
            Height = 23,
            AutoSize = true,
            Padding = new Padding(7, 0, 7, 0),
            Margin = new Padding(4, 4, 0, 0),
            Cursor = Cursors.Hand
        };
        button.FlatAppearance.BorderColor = BrightTheme.Border;
        button.FlatAppearance.BorderSize = 1;
        button.FlatAppearance.MouseOverBackColor = BrightTheme.Hover;
        button.FlatAppearance.MouseDownBackColor = BrightTheme.Selection;
        return button;
    }

    private Control BuildWorkspace()
    {
        var workspace = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 5,
            RowCount = 1,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        workspace.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 140));
        workspace.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 4));
        workspace.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        workspace.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 16));
        workspace.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 292));
        workspace.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));

        // 左侧节区 / 函数导航栏
        var railPanel = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        _railFlow = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill,
            FlowDirection = FlowDirection.TopDown,
            WrapContents = false,
            AutoScroll = true,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(2, 2, 0, 0)
        };
        _railFlow.Resize += (_, _) => LayoutRailItems();
        railPanel.Controls.Add(_railFlow);

        var sepLeft = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.SoftDivider,
            Margin = new Padding(0)
        };

        // 中间反汇编表
        var disasmPanel = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        var disasmLayout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 3,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        disasmLayout.RowStyles.Add(new RowStyle(SizeType.Absolute, 22));
        disasmLayout.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        disasmLayout.RowStyles.Add(new RowStyle(SizeType.Absolute, 24));

        var header = new DisassemblyHeaderControl { Dock = DockStyle.Fill };
        _instructionFlow = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill,
            FlowDirection = FlowDirection.TopDown,
            WrapContents = false,
            AutoScroll = true,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        _instructionFlow.Resize += OnInstructionFlowResize;

        var footer = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        _btnLoadMore = new Button
        {
            Text = "加载更多片段（按需继续反汇编）",
            FlatStyle = FlatStyle.Flat,
            BackColor = BrightTheme.Background,
            ForeColor = BrightTheme.TextMuted,
            Font = BrightTheme.FontSmall,
            Dock = DockStyle.Right,
            Width = 220,
            Height = 22,
            Cursor = Cursors.Hand,
            TabStop = true
        };
        _btnLoadMore.FlatAppearance.BorderColor = BrightTheme.Border;
        _btnLoadMore.FlatAppearance.BorderSize = 1;
        _btnLoadMore.FlatAppearance.MouseOverBackColor = BrightTheme.Hover;
        _btnLoadMore.Click += OnLoadMoreClick;
        footer.Controls.Add(_btnLoadMore);

        disasmLayout.Controls.Add(header, 0, 0);
        disasmLayout.Controls.Add(_instructionFlow, 0, 1);
        disasmLayout.Controls.Add(footer, 0, 2);
        disasmPanel.Controls.Add(disasmLayout);

        var sepRight = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.SurfaceMuted,
            Margin = new Padding(0)
        };

        // 右侧寄存器 / RFLAGS 面板
        var rightPanel = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        _rightFlow = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill,
            FlowDirection = FlowDirection.TopDown,
            WrapContents = false,
            AutoScroll = true,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        _rightFlow.Resize += OnRightFlowResize;
        BuildRightContent();
        rightPanel.Controls.Add(_rightFlow);

        workspace.Controls.Add(railPanel, 0, 0);
        workspace.Controls.Add(sepLeft, 1, 0);
        workspace.Controls.Add(disasmPanel, 2, 0);
        workspace.Controls.Add(sepRight, 3, 0);
        workspace.Controls.Add(rightPanel, 4, 0);
        return workspace;
    }

    private void BuildRightContent()
    {
        AddRightSection("寄存器");
        var regs = new[]
        {
            "RAX", "RBX", "RCX", "RDX", "RBP", "RSP", "RSI", "RDI",
            "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15"
        };
        foreach (var name in regs)
        {
            AddRegisterRow(name, RegisterDemoValue(name));
        }
        AddRegisterRow("RFLAGS", "0000000000000246");

        var flagGrid = new TableLayoutPanel
        {
            Width = 280,
            Height = 54,
            ColumnCount = 3,
            RowCount = 3,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0, 2, 0, 2),
            Padding = new Padding(2, 0, 2, 0)
        };
        for (var i = 0; i < 3; i++)
        {
            flagGrid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33.3333F));
            flagGrid.RowStyles.Add(new RowStyle(SizeType.Absolute, 18));
        }
        var flagNames = new[] { "CF", "PF", "AF", "ZF", "SF", "TF", "IF", "DF", "OF" };
        for (var i = 0; i < flagNames.Length; i++)
        {
            var chip = new FlatFlagChip
            {
                Text = flagNames[i],
                Dock = DockStyle.Fill,
                Margin = new Padding(1)
            };
            _flagChips[flagNames[i]] = chip;
            flagGrid.Controls.Add(chip, i % 3, i / 3);
        }
        _rightFlow.Controls.Add(flagGrid);

        AddRightSection("LastError / LastStatus");
        _rightFlow.Controls.Add(CreateRightLine("LastError   00000000 (ERROR_SUCCESS)"));
        _rightFlow.Controls.Add(CreateRightLine("LastStatus  00000000 (STATUS_SUCCESS)"));

        AddRightSection("段寄存器");
        var segGrid = new TableLayoutPanel
        {
            Width = 280,
            Height = 54,
            ColumnCount = 2,
            RowCount = 3,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0, 0, 0, 2),
            Padding = new Padding(2, 0, 2, 0)
        };
        segGrid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        segGrid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        for (var i = 0; i < 3; i++) segGrid.RowStyles.Add(new RowStyle(SizeType.Absolute, 18));
        var segs = new[] { "GS 002B", "FS 0053", "CS 0033", "DS 002B", "ES 002B", "SS 002B" };
        for (var i = 0; i < segs.Length; i++)
        {
            segGrid.Controls.Add(CreateRightLine(segs[i]), i % 2, i / 2);
        }
        _rightFlow.Controls.Add(segGrid);

        AddRightSection("FPU / SSE");
        _rightFlow.Controls.Add(CreateRightLine("x87r0  0000000000000000"));
        _rightFlow.Controls.Add(CreateRightLine("x87r1  0000000000000000"));
    }

    private void AddRightSection(string title)
    {
        _rightFlow.Controls.Add(new Label
        {
            Text = title,
            Font = BrightTheme.FontMedium,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.SurfaceMuted,
            Height = 17,
            Width = 280,
            TextAlign = ContentAlignment.MiddleLeft,
            Padding = new Padding(5, 0, 0, 0),
            Margin = new Padding(0, 4, 0, 0)
        });
    }

    private void AddRegisterRow(string name, string value)
    {
        var row = new RegisterRow
        {
            RegisterName = name,
            ValueText = value,
            Width = 280,
            Margin = new Padding(0)
        };
        _registerRows[name] = row;
        _rightFlow.Controls.Add(row);
    }

    private static Label CreateRightLine(string text)
    {
        return new Label
        {
            Text = text,
            Font = BrightTheme.FontMonoSmall,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.Background,
            Height = 18,
            Width = 280,
            TextAlign = ContentAlignment.MiddleLeft,
            Padding = new Padding(6, 0, 0, 0),
            Margin = new Padding(0)
        };
    }

    private static string RegisterDemoValue(string name)
    {
        return name switch
        {
            "RAX" => "0000000000000008",
            "RCX" => "0000000000000003",
            "RBP" => "00000088758AEE30",
            "RSP" => "00007FF700251000",
            "RSI" => "00007FF700251000",
            _ => "0000000000000000"
        };
    }

    private Control BuildDetailPanel()
    {
        var detail = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        var root = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 1));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        root.Controls.Add(new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = BrightTheme.Border,
            Margin = new Padding(0)
        }, 0, 0);

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(6, 2, 6, 2)
        };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 62F));
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 38F));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));

        // 左：指令语义
        var left = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 3,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0, 0, 8, 0),
            Padding = new Padding(0)
        };
        left.RowStyles.Add(new RowStyle(SizeType.Absolute, 24));
        left.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        left.RowStyles.Add(new RowStyle(SizeType.Absolute, 20));

        var instRow = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        instRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        instRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        _instLabel = new Label
        {
            Text = "cmp rax, 8",
            Font = BrightTheme.FontMonoTitle,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.Background,
            AutoSize = true,
            Margin = new Padding(0),
            TextAlign = ContentAlignment.MiddleLeft
        };
        _categoryLabel = new Label
        {
            Text = "比较 / 标志",
            Font = BrightTheme.FontSmall,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.Selection,
            AutoSize = true,
            Padding = new Padding(5, 2, 5, 2),
            Margin = new Padding(0, 2, 0, 0)
        };
        instRow.Controls.Add(_instLabel, 0, 0);
        instRow.Controls.Add(_categoryLabel, 1, 0);

        _descLabel = new Label
        {
            Text = "计算 RAX - 8 并更新标志位，但不保存减法结果；通常用于后续 je/jne/jl/jg 等条件跳转的判断。",
            Dock = DockStyle.Fill,
            Font = BrightTheme.FontBody,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.Background,
            TextAlign = ContentAlignment.TopLeft,
            AutoEllipsis = true,
            Margin = new Padding(0)
        };
        _pseudoLabel = new Label
        {
            Text = "伪代码：tmp = RAX - 8; RFLAGS = flags(tmp)",
            Dock = DockStyle.Fill,
            Font = BrightTheme.FontMonoSmall,
            ForeColor = BrightTheme.SyntaxMnemonic,
            BackColor = BrightTheme.Background,
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true,
            Margin = new Padding(0)
        };
        left.Controls.Add(instRow, 0, 0);
        left.Controls.Add(_descLabel, 0, 1);
        left.Controls.Add(_pseudoLabel, 0, 2);

        // 右：读写、控制流、副作用
        var right = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 5,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        for (var i = 0; i < 5; i++) right.RowStyles.Add(new RowStyle(SizeType.Absolute, 19));
        _flagNoteLabel = MakeDetailLine(19);
        _readsLabel = MakeDetailLine(19);
        _writesLabel = MakeDetailLine(19);
        _flowLabel = MakeDetailLine(19);
        _sideLabel = MakeDetailLine(19);
        right.Controls.Add(_flagNoteLabel, 0, 0);
        right.Controls.Add(_readsLabel, 0, 1);
        right.Controls.Add(_writesLabel, 0, 2);
        right.Controls.Add(_flowLabel, 0, 3);
        right.Controls.Add(_sideLabel, 0, 4);

        layout.Controls.Add(left, 0, 0);
        layout.Controls.Add(right, 1, 0);
        root.Controls.Add(layout, 0, 1);
        detail.Controls.Add(root);
        return detail;
    }

    private static Label MakeDetailLine(int height)
    {
        return new Label
        {
            Dock = DockStyle.Fill,
            Font = BrightTheme.FontMonoSmall,
            ForeColor = BrightTheme.Text,
            BackColor = BrightTheme.Background,
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true,
            Margin = new Padding(0)
        };
    }

    private Control BuildStatusBar()
    {
        var status = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = BrightTheme.Background,
            Margin = new Padding(0),
            Padding = new Padding(4, 0, 4, 0)
        };
        status.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        status.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        _statusLeft = new Label
        {
            Text = "只读取节区列表与入口；点击节区或函数后再解析当前片段",
            Dock = DockStyle.Fill,
            Font = BrightTheme.FontSmall,
            ForeColor = BrightTheme.TextMuted,
            BackColor = BrightTheme.Background,
            TextAlign = ContentAlignment.MiddleLeft,
            AutoEllipsis = true,
            Margin = new Padding(0)
        };
        _statusRight = new Label
        {
            Text = "尚未解析指令",
            AutoSize = true,
            Font = BrightTheme.FontSmall,
            ForeColor = BrightTheme.TextMuted,
            BackColor = BrightTheme.Background,
            TextAlign = ContentAlignment.MiddleRight,
            Margin = new Padding(0)
        };
        status.Controls.Add(_statusLeft, 0, 0);
        status.Controls.Add(_statusRight, 1, 0);
        return status;
    }
}
