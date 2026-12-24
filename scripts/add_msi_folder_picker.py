"""Add native folder selection to the EasyDRC Beta wizard (Windows Python 3.12)."""
import argparse
import hashlib
import shutil
from pathlib import Path
import msilib as m


def customize(path):
    db = m.OpenDatabase(str(path), m.MSIDBOPEN_TRANSACT)
    def sql(statement):
        view = db.OpenView(statement)
        view.Execute(None)
        return view

    def add(table, *rows):
        m.add_data(db, table, list(rows))

    if sql("SELECT `Dialog` FROM `Dialog` WHERE `Dialog`='ChooseFolder'").Fetch():
        raise ValueError('Folder selection already present')
    summary = db.GetSummaryInformation(1)
    summary.SetProperty(m.PID_REVNUMBER, m.gen_uuid())
    summary.Persist()
    del summary
    sql(f"UPDATE `Property` SET `Value`='{m.gen_uuid()}' WHERE `Property`='ProductCode'")
    secure = sql("SELECT `Value` FROM `Property` WHERE `Property`='SecureCustomProperties'").Fetch().GetString(1)
    sql(f"UPDATE `Property` SET `Value`='{secure};APP' WHERE `Property`='SecureCustomProperties'")
    # Restore the installed executable's directory unless the caller supplied APP.
    files = sql("SELECT `Component_`, `FileName` FROM `File`")
    component = next(row.GetString(1) for row in iter(files.Fetch, None)
                     if row.GetString(2).split('|')[-1] == 'easy_drc.exe')
    guid = sql(f"SELECT `ComponentId` FROM `Component` WHERE `Component`='{component}'").Fetch().GetString(1)
    add('CompLocator', ('ExistingFolder', guid, 0))
    add('AppSearch', ('SavedFolder', 'ExistingFolder'))
    add('CustomAction', ('RestoreFolder', 51, 'APP', '[SavedFolder]'))
    for seq in ('InstallUISequence', 'InstallExecuteSequence'):
        add(seq, ('RestoreFolder', 'SavedFolder AND NOT APP', 450))

    for page, caption in [('Welcome', '请选择安装位置'), ('UpdateDlg', '请选择新版的安装位置')]:
        sql(f"DELETE FROM `Control` WHERE `Dialog_`='{page}' AND `Control`='Info'")
        sql(f"UPDATE `Control` SET `Control_Next`='Folder' WHERE `Dialog_`='{page}' AND `Control`='Cancel'")
        add('Control',
            (page,'Info','Text',16,51,318,16,3,None,caption,None,None),
            (page,'Folder','PathEdit',16,72,244,20,3,'APP',None,'Browse',None),
            (page,'Browse','PushButton',266,71,68,22,3,None,'浏览…','OK',None),
            (page,'Hint','Text',16,103,318,30,3,None,'建议使用独立的 EasyDRC 文件夹，避免覆盖其他版本。',None,None))
        add('ControlEvent', (page,'Browse','SpawnDialog','ChooseFolder','1',1),
            (page,'OK','SetTargetPath','APP','1',1))
    dialog = m.Dialog(db,'ChooseFolder',50,50,350,244,3,'选择安装文件夹','Drive','Accept','Cancel')
    dialog.control('Drive','DirectoryCombo',14,12,185,80,3+0x70000,'APP',None,'Up',None)
    dialog.pushbutton('Up',205,11,60,21,3,'上一级','New').event('DirectoryListUp','0')
    dialog.pushbutton('New',269,11,68,21,3,'新建文件夹','Folders').event('DirectoryListNew','0')
    dialog.control('Folders','DirectoryList',14,39,322,125,3,'APP',None,'Path',None)
    dialog.control('Path','PathEdit',14,173,322,20,3,'APP',None,'Accept',None)
    ok = dialog.pushbutton('Accept',188,209,72,22,3,'确定','Cancel')
    ok.event('SetTargetPath','APP','1',1)
    ok.event('EndDialog','Return','1',2)
    cancel = dialog.pushbutton('Cancel',264,209,72,22,3,'取消','Drive')
    cancel.event('Reset','0','1',1)
    cancel.event('EndDialog','Return','1',2)
    db.Commit()
    db.Close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    if args.output.exists():
        parser.error('Choose an unused output path')
    shutil.copyfile(args.source, args.output)
    customize(args.output)
    digest = hashlib.sha256(args.output.read_bytes()).hexdigest()
    args.output.with_suffix('.msi.sha256').write_text(f'{digest}  {args.output.name}\n', encoding='ascii')

