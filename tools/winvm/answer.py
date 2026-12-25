"""The answer file for Windows' setup in the virtual machine, and its check.

`check` holds a file against what Microsoft documents: each setting, in the passes in which it
is allowed. DOCUMENTED has the settings that we use and no others, read on 2026-12-25 on the
pages of https://learn.microsoft.com/en-us/windows-hardware/customize/desktop/unattend/. The
schema itself comes only with Microsoft's own editor for these files, which is not installed.
"""
import re
import xml.etree.ElementTree as tree

SPACE = 'urn:schemas-microsoft-com:unattend'
STATE = 'http://schemas.microsoft.com/WMIConfig/2002/State'
USER, PASSWORD, COMPUTER = 'tester', 'Test-machine-1', 'VTR-TEST'

# A value is a pattern; a dictionary has the settings below; [..] is a list of such.
YES_NO = r'true|false'
NUMBER = r'\d{1,6}'
LANGUAGE = r'[a-z]{2}-[A-Z]{2}'
PASSWORD_PARTS = {'Value': r'.{1,127}', 'PlainText': YES_NO}
DOCUMENTED = {
    ('Microsoft-Windows-International-Core-WinPE', 'windowsPE'): {
        'SetupUILanguage': {'UILanguage': LANGUAGE},
        'InputLocale': LANGUAGE, 'SystemLocale': LANGUAGE, 'UILanguage': LANGUAGE,
        'UserLocale': LANGUAGE},
    ('Microsoft-Windows-Setup', 'windowsPE'): {
        'DiskConfiguration': {
            'WillShowUI': r'Always|OnError|Never',
            'Disk': [{
                'DiskID': NUMBER, 'WillWipeDisk': YES_NO,
                'CreatePartitions': {'CreatePartition': [{
                    'Order': NUMBER, 'Type': r'Primary|EFI|MSR|Extended|Logical',
                    'Size': NUMBER, 'Extend': YES_NO}]},
                'ModifyPartitions': {'ModifyPartition': [{
                    'Order': NUMBER, 'PartitionID': NUMBER, 'Format': r'FAT32|NTFS',
                    'Label': r'\w{1,32}', 'Letter': r'[C-Z]'}]}}]},
        'ImageInstall': {'OSImage': {
            'InstallFrom': {'MetaData': [{
                'Key': r'/IMAGE/(INDEX|NAME|DESCRIPTION)', 'Value': r'.{1,99}'}]},
            'InstallTo': {'DiskID': NUMBER, 'PartitionID': NUMBER},
            'WillShowUI': r'Always|OnError|Never'}},
        'DynamicUpdate': {'Enable': YES_NO, 'WillShowUI': r'Always|OnError|Never'},
        'UserData': {'AcceptEula': YES_NO, 'FullName': r'.{1,99}',
                     'Organization': r'.{1,99}'}},
    ('Microsoft-Windows-Deployment', 'specialize'): {
        'RunSynchronous': {'RunSynchronousCommand': [{
            'Order': NUMBER, 'Path': r'.{1,259}', 'Description': r'.{1,259}',
            'WillReboot': r'Always|OnRequest|Never'}]}},
    ('Microsoft-Windows-Shell-Setup', 'specialize'): {
        'ComputerName': r'[A-Z0-9-]{1,15}', 'TimeZone': r'[\w ]{1,64}'},
    ('Microsoft-Windows-International-Core', 'oobeSystem'): {
        'InputLocale': LANGUAGE, 'SystemLocale': LANGUAGE, 'UILanguage': LANGUAGE,
        'UserLocale': LANGUAGE},
    ('Microsoft-Windows-Shell-Setup', 'oobeSystem'): {
        'OOBE': {'HideEULAPage': YES_NO, 'HideOnlineAccountScreens': YES_NO,
                 'HideOEMRegistrationScreen': YES_NO, 'HideWirelessSetupInOOBE': YES_NO,
                 'ProtectYourPC': r'[123]'},
        'UserAccounts': {'LocalAccounts': {'LocalAccount': [{
            'Name': r'\w{1,20}', 'DisplayName': r'.{1,99}', 'Description': r'.{1,99}',
            'Group': r'[\w ;]{1,99}', 'Password': PASSWORD_PARTS}]}},
        'AutoLogon': {'Enabled': YES_NO, 'Username': r'\w{1,20}', 'LogonCount': NUMBER,
                      'Password': PASSWORD_PARTS},
        'FirstLogonCommands': {'SynchronousCommand': [{
            'Order': NUMBER, 'CommandLine': r'.{1,1024}', 'Description': r'.{1,256}',
            'RequiresUserInput': YES_NO}]}},
}

# No diagnostic data but the least; Enterprise may set 0 (Microsoft: "Security", in its page on
# Windows' diagnostic data). No encryption of the disk, which would only cost time and space.
POLICIES = (
    (r'HKLM\SOFTWARE\Policies\Microsoft\Windows\DataCollection', 'AllowTelemetry', 0),
    (r'HKLM\SOFTWARE\Policies\Microsoft\Windows\CloudContent', 'DisableWindowsConsumerFeatures',
     1),
    (r'HKLM\SYSTEM\CurrentControlSet\Control\BitLocker', 'PreventDeviceEncryption', 1),
)
FIRST_LOGON = (
    'powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "'
    "$stick = (Get-Volume -FileSystemLabel VTRFILES).DriveLetter; "
    "& ($stick + ':\\guest\\agent.ps1') -Install\"")


def _settings():
    locale = {'InputLocale': 'en-US', 'SystemLocale': 'en-US', 'UILanguage': 'en-US',
              'UserLocale': 'en-US'}
    password = {'Value': PASSWORD, 'PlainText': 'true'}
    return [
        ('windowsPE', 'Microsoft-Windows-International-Core-WinPE',
         {'SetupUILanguage': {'UILanguage': 'en-US'}, **locale}),
        ('windowsPE', 'Microsoft-Windows-Setup', {
            'DiskConfiguration': {
                'WillShowUI': 'OnError',
                'Disk': [{
                    'DiskID': '0', 'WillWipeDisk': 'true',
                    'CreatePartitions': {'CreatePartition': [
                        {'Order': '1', 'Type': 'EFI', 'Size': '300'},
                        {'Order': '2', 'Type': 'MSR', 'Size': '16'},
                        {'Order': '3', 'Type': 'Primary', 'Extend': 'true'}]},
                    'ModifyPartitions': {'ModifyPartition': [
                        {'Order': '1', 'PartitionID': '1', 'Format': 'FAT32',
                         'Label': 'System'},
                        {'Order': '2', 'PartitionID': '3', 'Format': 'NTFS',
                         'Label': 'Windows', 'Letter': 'C'}]}}]},
            'ImageInstall': {'OSImage': {
                'InstallFrom': {'MetaData': [{'Key': '/IMAGE/INDEX', 'Value': '1'}]},
                'InstallTo': {'DiskID': '0', 'PartitionID': '3'},
                'WillShowUI': 'OnError'}},
            'DynamicUpdate': {'Enable': 'false', 'WillShowUI': 'Never'},
            'UserData': {'AcceptEula': 'true', 'FullName': USER, 'Organization': 'test'}}),
        ('specialize', 'Microsoft-Windows-Deployment', {
            'RunSynchronous': {'RunSynchronousCommand': [
                {'Order': str(order), 'Description': name,
                 'Path': f'reg.exe add "{key}" /v {name} /t REG_DWORD /d {value} /f'}
                for order, (key, name, value) in enumerate(POLICIES, 1)]}}),
        ('specialize', 'Microsoft-Windows-Shell-Setup',
         {'ComputerName': COMPUTER, 'TimeZone': 'UTC'}),
        ('oobeSystem', 'Microsoft-Windows-International-Core', locale),
        ('oobeSystem', 'Microsoft-Windows-Shell-Setup', {
            'OOBE': {'HideEULAPage': 'true', 'HideOnlineAccountScreens': 'true',
                     'HideOEMRegistrationScreen': 'true', 'HideWirelessSetupInOOBE': 'true',
                     'ProtectYourPC': '3'},
            'UserAccounts': {'LocalAccounts': {'LocalAccount': [
                {'Name': USER, 'DisplayName': USER, 'Group': 'Administrators',
                 'Password': password}]}},
            'AutoLogon': {'Enabled': 'true', 'Username': USER, 'LogonCount': '999',
                          'Password': password},
            'FirstLogonCommands': {'SynchronousCommand': [
                {'Order': '1', 'Description': 'the experiment', 'CommandLine': FIRST_LOGON}]}}),
    ]


def _add(parent, name, value):
    if isinstance(value, list):
        for one in value:
            _add(parent, name, one).set(f'{{{STATE}}}action', 'add')
        return None
    made = tree.SubElement(parent, f'{{{SPACE}}}{name}')
    if isinstance(value, dict):
        for below, its in value.items():
            _add(made, below, its)
    else:
        made.text = value
    return made


def text():
    tree.register_namespace('', SPACE)
    tree.register_namespace('wcm', STATE)
    root = tree.Element(f'{{{SPACE}}}unattend')
    root.append(tree.Comment(
        ' For the virtual machine of tools/winvm alone: it wipes the first disk without asking. '))
    passes = {}
    for step, component, settings in _settings():
        if step not in passes:
            passes[step] = tree.SubElement(root, f'{{{SPACE}}}settings', {'pass': step})
        made = tree.SubElement(passes[step], f'{{{SPACE}}}component', {
            'name': component, 'processorArchitecture': 'amd64',
            'publicKeyToken': '31bf3856ad364e35', 'language': 'neutral',
            'versionScope': 'nonSxS'})
        for name, value in settings.items():
            _add(made, name, value)
    tree.indent(root)
    return tree.tostring(root, encoding='unicode', xml_declaration=False)


def _compare(element, allowed, where, wrong):
    if isinstance(allowed, str):
        if len(element) or not re.fullmatch(allowed, element.text or ''):
            wrong.append(f'{where}: {element.text!r}')
        return
    seen = set()
    for below in element:
        name = below.tag.removeprefix(f'{{{SPACE}}}')
        its = allowed.get(name)
        if its is None:
            wrong.append(f'{where}/{name}: not documented there')
            continue
        if isinstance(its, list):
            if below.get(f'{{{STATE}}}action') != 'add':
                wrong.append(f'{where}/{name}: without wcm:action="add"')
            its = its[0]
        elif name in seen:
            wrong.append(f'{where}/{name}: twice')
        seen.add(name)
        _compare(below, its, f'{where}/{name}', wrong)


def check(xml):
    """What is wrong with an answer file, by the table above: a list of sentences."""
    try:
        root = tree.fromstring(xml)
    except tree.ParseError as why:
        return [f'no XML: {why}']
    wrong = []
    if root.tag != f'{{{SPACE}}}unattend':
        wrong.append('its first element is not unattend')
    for settings in root:
        if not isinstance(settings.tag, str):  # a comment
            continue
        for component in settings:
            place = component.get('name'), settings.get('pass')
            allowed = DOCUMENTED.get(place)
            if allowed is None:
                wrong.append(f'{place[0]} in {place[1]}: not documented')
            else:
                _compare(component, allowed, place[0], wrong)
    return wrong
